#include <algorithm>
#include <array>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <limits.h>
#include <wchar.h>
#include <stdlib.h>
#include <ctype.h>
#include <fcntl.h>

#if __MLIBC_POSIX_OPTION
#include <unistd.h>
#include <sys/stat.h>
#endif

#include <bits/ensure.h>
#include <mlibc/debug.hpp>
#include <mlibc/file-window.hpp>
#include <mlibc/all-sysdeps.hpp>
#include <mlibc/allocator.hpp>
#include <mlibc/lock.hpp>
#include <mlibc/locale.hpp>
#include <mlibc/bitutil.hpp>
#include <mlibc/strings.hpp>
#include <mlibc/time.hpp>

#include <frg/mutex.hpp>
#include <frg/string.hpp>
#include <frg/vector.hpp>

// The DST rules to use if TZ has no rules and we can't load posixinfo.
// POSIX does not specify the default DST rules, for historical reasons
// America/New_York is a common default.
#define TZ_DEFAULT_RULE_STRING ",M3.2.0,M11.1.0"

namespace {

const char __utc[] = "UTC";

} // namespace

// Variables defined by POSIX.
int daylight;
long timezone;
// [0] holds normal time, [1] holds DST; UTC until tzset().
char *tzname[2] = {const_cast<char *>("UTC"), const_cast<char *>("UTC")};

static FutexLock __time_lock;

// Function taken from musl
clock_t clock(void) {
	struct timespec ts;

	if(clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts))
		return -1;

	if(ts.tv_sec > LONG_MAX / 1000000 || ts.tv_nsec / 1000 > LONG_MAX - 1000000 * ts.tv_sec)
		return -1;

	return ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

double difftime(time_t a, time_t b) {
	return a - b;
}

/* There is no other implemented value than TIME_UTC; all other values
 * are considered erroneous. */
// Function taken from musl
int timespec_get(struct timespec *ts, int base) {
	if(base != TIME_UTC)
		return 0;
	int ret = clock_gettime(CLOCK_REALTIME, ts);
	return ret < 0 ? 0 : base;
}

char *asctime(const struct tm *ptr) {
	static char buf[26];
	return asctime_r(ptr, buf);
}

char *ctime(const time_t *timer) {
	struct tm *tm = localtime(timer);
	if(!tm) {
		return nullptr;
	}
	return asctime(tm);
}

struct tm *gmtime(const time_t *unix_gmt) {
	static thread_local struct tm per_thread_tm;
	return gmtime_r(unix_gmt, &per_thread_tm);
}

struct tm *localtime(const time_t *unix_gmt) {
	tzset();
	static thread_local struct tm per_thread_tm;
	return localtime_r(unix_gmt, &per_thread_tm);
}

size_t strftime(
    char *__restrict dest,
    size_t max_size,
    const char *__restrict format,
    const struct tm *__restrict tm
) {
	return mlibc::strftime(dest, max_size, format, tm, mlibc::getActiveLocale());
}

size_t wcsftime(
    wchar_t *__restrict dest,
    size_t max_size,
    const wchar_t *__restrict format,
    const struct tm *__restrict tm
) {
	return mlibc::strftime(dest, max_size, format, tm, mlibc::getActiveLocale());
}

namespace {

// --- Calendar arithmetic, on the proleptic Gregorian calendar. ---

constexpr time_t secsPerDay = 86400;

time_t floor_div(time_t a, time_t b) {
	time_t q = a / b;
	if ((a % b) != 0 && ((a < 0) != (b < 0)))
		q--;
	return q;
}

bool is_leap_year(long long year) {
	return (year % 4 == 0 && (year % 100 != 0 || year % 400 == 0));
}

// Days from 1970-01-01 to the date; month 1-12.
time_t days_from_civil(long long y, unsigned int m, unsigned int d) {
	y -= m <= 2;
	long long era = (y >= 0 ? y : y - 399) / 400;
	long long yoe = y - era * 400;
	long long doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
	long long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
	return era * 146097 + doe - 719468;
}

void civil_from_days(time_t days, long long *year, unsigned int *month, unsigned int *day) {
	time_t z = days + 719468;
	time_t era = (z >= 0 ? z : z - 146096) / 146097;
	unsigned int doe = static_cast<unsigned int>(z - era * 146097);
	unsigned int yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
	long long y = static_cast<long long>(yoe) + era * 400;
	unsigned int doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
	unsigned int mp = (5 * doy + 2) / 153;
	unsigned int d = doy - (153 * mp + 2) / 5 + 1;
	unsigned int m = mp < 10 ? mp + 3 : mp - 9;

	*year = y + (m <= 2);
	*month = m;
	*day = d;
}

// 0: Sunday. 1970-01-01 was a Thursday.
int weekday_from_days(time_t days) {
	return static_cast<int>(((days % 7) + 11) % 7);
}

int month_length(long long year, unsigned int month) {
	static const int len[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
	return len[month - 1] + (month == 2 && is_leap_year(year));
}

// The broken-down time of t at utoff seconds east of UT; false if its
// year does not fit an int.
bool fill_tm(time_t t, long utoff, bool isdst, const char *zone, struct tm *res) {
	if ((utoff > 0 && t > LLONG_MAX - utoff) || (utoff < 0 && t < LLONG_MIN - utoff))
		return false;
	time_t local = t + utoff;
	time_t days = floor_div(local, secsPerDay);
	time_t secs = local - days * secsPerDay;
	long long year;
	unsigned int month, day;

	civil_from_days(days, &year, &month, &day);
	if (year - 1900 > INT_MAX || year - 1900 < INT_MIN)
		return false;
	res->tm_sec = static_cast<int>(secs % 60);
	res->tm_min = static_cast<int>(secs / 60 % 60);
	res->tm_hour = static_cast<int>(secs / 3600);
	res->tm_mday = static_cast<int>(day);
	res->tm_mon = static_cast<int>(month) - 1;
	res->tm_year = static_cast<int>(year - 1900);
	res->tm_wday = weekday_from_days(days);
	res->tm_yday = static_cast<int>(days - days_from_civil(year, 1, 1));
	res->tm_isdst = isdst;
	res->tm_gmtoff = utoff;
	res->tm_zone = zone;
	return true;
}

// The seconds a struct tm's fields add up to, read as UT; its fields may
// be out of their ranges. False on overflow.
bool tm_seconds(const struct tm *tm, time_t *out) {
	long long year = tm->tm_year + 1900LL;
	long long mon = tm->tm_mon;
	year += mon / 12;
	mon %= 12;
	if (mon < 0) {
		mon += 12;
		year--;
	}
	if (year > 1000000000LL || year < -1000000000LL)
		return false;
	time_t days = days_from_civil(year, static_cast<unsigned int>(mon) + 1, 1);
	time_t secs;
	if (__builtin_add_overflow(days, static_cast<time_t>(tm->tm_mday) - 1, &days)
			|| __builtin_mul_overflow(days, secsPerDay, &secs)
			|| __builtin_add_overflow(secs, static_cast<time_t>(tm->tm_hour) * 3600, &secs)
			|| __builtin_add_overflow(secs, static_cast<time_t>(tm->tm_min) * 60, &secs)
			|| __builtin_add_overflow(secs, static_cast<time_t>(tm->tm_sec), &secs))
		return false;
	*out = secs;
	return true;
}

// --- Time zones. ---
//
// The zone is TZ's: a TZif file (RFC 8536; "/etc/localtime" when TZ is
// unset, a name under $TZDIR or /usr/share/zoneinfo, or an absolute path,
// with or without a leading ':') or else a POSIX TZ string. A file's
// transitions are read from its 64-bit data, and its footer's TZ string
// gives the time after the last of them. Abbreviations are kept for good
// (tm_zone points at them); the zone is read again when TZ changes, or
// when tzset(), localtime() or mktime() finds the file changed.

struct TzType {
	long utoff;
	bool isdst;
	const char *abbr;
};

struct TzRule {
	char kind; // 'J': Jn, 'N': n, 'M': Mm.w.d
	int day;
	int week;
	int month;
	long time; // seconds after local midnight; may be negative
};

struct TzPosix {
	TzType std;
	TzType dst;
	bool hasDst;
	TzRule start;
	TzRule end;
};

struct TzZone {
	frg::vector<int64_t, MemoryAllocator> times{getAllocator()};
	frg::vector<uint8_t, MemoryAllocator> idx{getAllocator()};
	frg::vector<TzType, MemoryAllocator> types{getAllocator()};
	bool hasPosix = false;
	TzPosix posix;
};

struct Abbr {
	Abbr *next;
	char name[];
};

Abbr *abbrs;

// The abbreviation's copy that lasts.
const char *intern(const char *s, size_t n) {
	for (Abbr *a = abbrs; a; a = a->next)
		if (!strncmp(a->name, s, n) && a->name[n] == '\0')
			return a->name;
	Abbr *a = static_cast<Abbr *>(getAllocator().allocate(sizeof(Abbr) + n + 1));
	memcpy(a->name, s, n);
	a->name[n] = '\0';
	a->next = abbrs;
	abbrs = a;
	return a->name;
}

TzZone *curZone;
frg::string<MemoryAllocator> curKey{getAllocator()}; // TZ's value
bool curKeySet;     // whether TZ was set
bool curFromFile;
frg::string<MemoryAllocator> curPath{getAllocator()};
struct stat curStat;

// [+-]hh[:mm[:ss]], hours below 168. Returns past it, or nullptr.
const char *tz_offset(const char *s, long *out) {
	bool neg = false;
	if (*s == '+' || *s == '-')
		neg = *s++ == '-';
	if (!isdigit(static_cast<unsigned char>(*s)))
		return nullptr;
	long h = 0, m = 0, sec = 0;
	while (isdigit(static_cast<unsigned char>(*s))) {
		h = h * 10 + (*s++ - '0');
		if (h > 167)
			return nullptr;
	}
	if (*s == ':') {
		s++;
		if (!isdigit(static_cast<unsigned char>(s[0])) || !isdigit(static_cast<unsigned char>(s[1])))
			return nullptr;
		m = (s[0] - '0') * 10 + (s[1] - '0');
		s += 2;
		if (m > 59)
			return nullptr;
		if (*s == ':') {
			s++;
			if (!isdigit(static_cast<unsigned char>(s[0])) || !isdigit(static_cast<unsigned char>(s[1])))
				return nullptr;
			sec = (s[0] - '0') * 10 + (s[1] - '0');
			s += 2;
			if (sec > 60)
				return nullptr;
		}
	}
	*out = (h * 3600 + m * 60 + sec) * (neg ? -1 : 1);
	return s;
}

// A name: three or more letters, or <...> of letters, digits, + and -.
const char *tz_name(const char *s, const char **name, size_t *len) {
	if (*s == '<') {
		const char *p = ++s;
		while (isalnum(static_cast<unsigned char>(*p)) || *p == '+' || *p == '-')
			p++;
		if (*p != '>' || p - s < 3)
			return nullptr;
		*name = s;
		*len = p - s;
		return p + 1;
	}
	const char *p = s;
	while (isalpha(static_cast<unsigned char>(*p)))
		p++;
	if (p - s < 3)
		return nullptr;
	*name = s;
	*len = p - s;
	return p;
}

const char *tz_number(const char *s, int lo, int hi, int *out) {
	if (!isdigit(static_cast<unsigned char>(*s)))
		return nullptr;
	int n = 0;
	while (isdigit(static_cast<unsigned char>(*s))) {
		n = n * 10 + (*s++ - '0');
		if (n > hi)
			return nullptr;
	}
	if (n < lo)
		return nullptr;
	*out = n;
	return s;
}

// date[/time]: Jn, n or Mm.w.d.
const char *tz_rule(const char *s, TzRule *r) {
	if (*s == 'J') {
		r->kind = 'J';
		s = tz_number(s + 1, 1, 365, &r->day);
	} else if (*s == 'M') {
		r->kind = 'M';
		if (!(s = tz_number(s + 1, 1, 12, &r->month)) || *s++ != '.')
			return nullptr;
		if (!(s = tz_number(s, 1, 5, &r->week)) || *s++ != '.')
			return nullptr;
		s = tz_number(s, 0, 6, &r->day);
	} else {
		r->kind = 'N';
		s = tz_number(s, 0, 365, &r->day);
	}
	if (!s)
		return nullptr;
	r->time = 2 * 3600;
	if (*s == '/')
		s = tz_offset(s + 1, &r->time);
	return s;
}

// A whole POSIX TZ string; false if it is not one.
bool tz_parse(const char *s, TzPosix *p) {
	const char *name;
	size_t len;
	long off;

	if (!(s = tz_name(s, &name, &len)) || !(s = tz_offset(s, &off)))
		return false;
	p->std = {-off, false, intern(name, len)};
	p->hasDst = false;
	if (*s == '\0')
		return true;
	if (!(s = tz_name(s, &name, &len)))
		return false;
	p->hasDst = true;
	p->dst = {p->std.utoff + 3600, true, intern(name, len)};
	if (*s != ',' && *s != '\0') {
		if (!(s = tz_offset(s, &off)))
			return false;
		p->dst.utoff = -off;
	}
	if (*s == '\0')
		s = TZ_DEFAULT_RULE_STRING;
	if (*s++ != ',' || !(s = tz_rule(s, &p->start)) || *s++ != ','
			|| !(s = tz_rule(s, &p->end)))
		return false;
	return *s == '\0';
}

// The rule's local time in the year, in seconds from the epoch.
time_t rule_time(const TzRule &r, long long year) {
	time_t days = days_from_civil(year, 1, 1);
	if (r.kind == 'J') {
		days += r.day - 1 + (is_leap_year(year) && r.day >= 60);
	} else if (r.kind == 'N') {
		days += r.day;
	} else {
		time_t first = days_from_civil(year, r.month, 1);
		int mday = 1 + (r.day - weekday_from_days(first) + 7) % 7 + (r.week - 1) * 7;
		if (mday > month_length(year, r.month))
			mday -= 7;
		days = first + mday - 1;
	}
	return days * secsPerDay + r.time;
}

const TzType &posix_type(const TzPosix &p, time_t t) {
	if (!p.hasDst)
		return p.std;
	long long year;
	unsigned int month, day;
	civil_from_days(floor_div(t + p.std.utoff, secsPerDay), &year, &month, &day);
	time_t start = rule_time(p.start, year) - p.std.utoff;
	time_t end = rule_time(p.end, year) - p.dst.utoff;
	if (start >= end) {
		// DST over the new year (the south): standard time between.
		return end <= t && t < start ? p.std : p.dst;
	}
	// DST within each year; a year's may run into the next (all year).
	for (long long y = year - 1; y <= year + 1; y++) {
		start = rule_time(p.start, y) - p.std.utoff;
		end = rule_time(p.end, y) - p.dst.utoff;
		if (start <= t && t < end)
			return p.dst;
	}
	return p.std;
}

const TzType &zone_type(const TzZone &z, time_t t) {
	size_t n = z.times.size();
	if (n == 0)
		return z.hasPosix ? posix_type(z.posix, t) : z.types[0];
	if (t < z.times[0])
		return z.types[0];
	if (t > z.times[n - 1] && z.hasPosix)
		return posix_type(z.posix, t);
	size_t lo = 0, hi = n; // the last transition at or before t
	while (hi - lo > 1) {
		size_t mid = (lo + hi) / 2;
		if (z.times[mid] <= t)
			lo = mid;
		else
			hi = mid;
	}
	return z.types[z.idx[lo]];
}

// The type of the kind (DST or not) in effect nearest t: the footer's
// past the transitions, else the latest transition's before t, else the
// first after it. Null if the zone has none.
const TzType *kind_near(const TzZone &z, time_t t, bool isdst) {
	size_t n = z.times.size();
	if (z.hasPosix && (n == 0 || t > z.times[n - 1])) {
		if (!isdst)
			return &z.posix.std;
		if (z.posix.hasDst)
			return &z.posix.dst;
	}
	size_t pos = 0;
	while (pos < n && z.times[pos] <= t)
		pos++;
	for (size_t i = pos; i-- > 0;)
		if (z.types[z.idx[i]].isdst == isdst)
			return &z.types[z.idx[i]];
	for (size_t i = pos; i < n; i++)
		if (z.types[z.idx[i]].isdst == isdst)
			return &z.types[z.idx[i]];
	if (z.hasPosix && z.posix.hasDst)
		return isdst ? &z.posix.dst : &z.posix.std;
	for (size_t i = 0; i < z.types.size(); i++)
		if (z.types[i].isdst == isdst)
			return &z.types[i];
	return nullptr;
}

uint32_t be32(const unsigned char *p) {
	return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
}

// A TZif file's contents, n bytes, into z; false if it is not one.
bool tzif_parse(const unsigned char *d, size_t n, TzZone *z) {
	if (n < 44 || memcmp(d, "TZif", 4))
		return false;
	char version = static_cast<char>(d[4]);
	size_t timesize = 4;
	for (int pass = 0;; pass++) {
		if (n < 44 || memcmp(d, "TZif", 4))
			return false;
		uint32_t isutcnt = be32(d + 20), isstdcnt = be32(d + 24), leapcnt = be32(d + 28);
		uint32_t timecnt = be32(d + 32), typecnt = be32(d + 36), charcnt = be32(d + 40);
		if (typecnt == 0 || typecnt > 256 || charcnt == 0 || timecnt > 100000 || leapcnt > 100000
				|| (isutcnt && isutcnt != typecnt) || (isstdcnt && isstdcnt != typecnt))
			return false;
		size_t size = timecnt * timesize + timecnt + typecnt * 6 + charcnt
			+ leapcnt * (timesize + 4) + isstdcnt + isutcnt;
		if (n - 44 < size)
			return false;
		if (pass == 0 && version != '\0') {
			// Version 2 and on: the 64-bit data follows.
			d += 44 + size;
			n -= 44 + size;
			timesize = 8;
			continue;
		}
		const unsigned char *p = d + 44;
		const unsigned char *idx = p + timecnt * timesize;
		const unsigned char *ti = idx + timecnt;
		const char *chars = reinterpret_cast<const char *>(ti + typecnt * 6);
		if (chars[charcnt - 1] != '\0')
			return false;
		z->times.resize(timecnt);
		z->idx.resize(timecnt);
		for (uint32_t i = 0; i < timecnt; i++) {
			int64_t t;
			if (timesize == 8)
				t = static_cast<int64_t>((uint64_t(be32(p + i * 8)) << 32) | be32(p + i * 8 + 4));
			else
				t = static_cast<int32_t>(be32(p + i * 4));
			if (idx[i] >= typecnt || (i && t <= z->times[i - 1]))
				return false;
			z->times[i] = t;
			z->idx[i] = idx[i];
		}
		z->types.resize(typecnt);
		for (uint32_t i = 0; i < typecnt; i++) {
			const unsigned char *e = ti + i * 6;
			if (e[5] >= charcnt || e[4] > 1)
				return false;
			z->types[i] = {static_cast<int32_t>(be32(e)), e[4] != 0,
				intern(chars + e[5], strlen(chars + e[5]))};
		}
		// The footer: "\n" TZ "\n", the TZ string possibly empty.
		if (timesize == 8) {
			const char *f = reinterpret_cast<const char *>(d + 44 + size);
			size_t left = n - 44 - size;
			if (left >= 2 && f[0] == '\n') {
				const char *end = static_cast<const char *>(memchr(f + 1, '\n', left - 1));
				if (end && end - f - 1 < 128) {
					char buf[128];
					memcpy(buf, f + 1, end - f - 1);
					buf[end - f - 1] = '\0';
					z->hasPosix = buf[0] && tz_parse(buf, &z->posix);
				}
			}
		}
		return true;
	}
}

bool tzif_load(const char *path, TzZone *z, struct stat *st) {
	int fd;
	if (mlibc::sysdep<Open>(path, O_RDONLY | O_CLOEXEC, 0, &fd))
		return false;
	bool ok = false;
	if (!mlibc::sysdep<Stat>(mlibc::fsfd_target::fd, fd, "", 0, st)
			&& S_ISREG(st->st_mode) && st->st_size > 0 && st->st_size <= 1024 * 1024) {
		size_t n = st->st_size, got = 0;
		auto *buf = static_cast<unsigned char *>(getAllocator().allocate(n));
		while (got < n) {
			ssize_t r;
			if (mlibc::sysdep<Read>(fd, buf + got, n - got, &r) || r <= 0)
				break;
			got += r;
		}
		ok = got == n && tzif_parse(buf, n, z);
		getAllocator().free(buf);
	}
	mlibc::sysdep<Close>(fd);
	return ok;
}

// The file a TZ value names, if it can name one.
bool tz_path(const char *tz, frg::string<MemoryAllocator> &path) {
	if (*tz == ':')
		tz++;
	if (*tz == '\0')
		return false;
	if (*tz == '/') {
		path = frg::string<MemoryAllocator>{tz, getAllocator()};
		return true;
	}
	// Under the zone directory, without leaving it.
	if (*tz == '.' || strstr(tz, "/../") || strstr(tz, "/./"))
		return false;
	size_t n = strlen(tz);
	if (n >= 3 && !strcmp(tz + n - 3, "/.."))
		return false;
	const char *dir = getenv("TZDIR");
	if (!dir || *dir != '/')
		dir = "/usr/share/zoneinfo";
	path = frg::string<MemoryAllocator>{dir, getAllocator()};
	path += "/";
	path += tz;
	return true;
}

void set_utc(TzZone *z) {
	z->types.resize(1);
	z->types[0] = {0, false, intern("UTC", 3)};
}

// Sets tzname, timezone and daylight from the zone: the latest standard
// and DST types, of the transitions and then the TZ string; daylight if
// DST ever applied.
void set_globals(const TzZone &z) {
	const TzType *std = nullptr, *dst = nullptr;
	if (z.types[0].isdst)
		dst = &z.types[0];
	else
		std = &z.types[0];
	for (size_t i = 0; i < z.idx.size(); i++) {
		const TzType &t = z.types[z.idx[i]];
		if (t.isdst)
			dst = &t;
		else
			std = &t;
	}
	if (z.hasPosix) {
		std = &z.posix.std;
		if (z.posix.hasDst)
			dst = &z.posix.dst;
	}
	if (!std)
		std = dst;
	tzname[0] = const_cast<char *>(std->abbr);
	tzname[1] = const_cast<char *>(dst ? dst->abbr : std->abbr);
	timezone = -std->utoff;
	daylight = dst != nullptr;
}

// Assumes __time_lock is taken. With recheck, a zone's file is looked at
// again even if TZ is as it was.
void do_tzset(bool recheck) {
	const char *tz = getenv("TZ");
	bool set = tz != nullptr;
	if (!set)
		tz = "/etc/localtime";

	if (curZone && set == curKeySet && curKey == tz) {
		if (!curFromFile || !recheck)
			return;
		struct stat st;
		if (!mlibc::sysdep<Stat>(mlibc::fsfd_target::path, -1, curPath.data(), 0, &st)
				&& st.st_dev == curStat.st_dev && st.st_ino == curStat.st_ino
				&& st.st_size == curStat.st_size
				&& st.st_mtim.tv_sec == curStat.st_mtim.tv_sec
				&& st.st_mtim.tv_nsec == curStat.st_mtim.tv_nsec)
			return;
	}

	auto *z = frg::construct<TzZone>(getAllocator());
	frg::string<MemoryAllocator> path{getAllocator()};
	bool fromFile = false;
	struct stat st{};
	if (*tz == '\0') {
		set_utc(z);
	} else if (tz_path(tz, path) && tzif_load(path.data(), z, &st)) {
		fromFile = true;
	} else {
		z->times.clear();
		z->idx.clear();
		z->types.clear();
		z->hasPosix = false;
		if (*tz != ':' && tz_parse(tz, &z->posix)) {
			z->hasPosix = true;
			z->types.resize(1);
			z->types[0] = z->posix.std;
		} else {
			set_utc(z);
		}
	}
	if (curZone)
		frg::destruct(getAllocator(), curZone);
	curZone = z;
	curKey = frg::string<MemoryAllocator>{tz, getAllocator()};
	curKeySet = set;
	curFromFile = fromFile;
	curPath = path;
	curStat = st;
	set_globals(*z);
}

} // namespace

void tzset(void) {
	frg::unique_lock<FutexLock> lock(__time_lock);
	do_tzset(true);
}

// POSIX extensions.

int nanosleep(const struct timespec *req, struct timespec *rem) {
	if (req->tv_sec < 0 || req->tv_nsec > 999999999 || req->tv_nsec < 0) {
		errno = EINVAL;
		return -1;
	}

	if constexpr (!mlibc::IsImplemented<Sleep>) {
		MLIBC_MISSING_SYSDEP();
		__ensure(!"Cannot continue without sys_sleep()");
	}

	struct timespec tmp = *req;

	int e = mlibc::sysdep_or_panic<Sleep>(&tmp.tv_sec, &tmp.tv_nsec);
	if (!e)
		return 0;
	else if (e == EINTR && rem)
		*rem = tmp;

	errno = e;
	return -1;
}

int clock_getres(clockid_t clockid, struct timespec *res) {
	if(int e = mlibc::sysdep_or_enosys<ClockGetres>(clockid, &res->tv_sec, &res->tv_nsec); e) {
		errno = e;
		return -1;
	}
	return 0;
}

int clock_gettime(clockid_t clock, struct timespec *time) {
	if(int e = mlibc::sysdep<ClockGet>(clock, &time->tv_sec, &time->tv_nsec); e) {
		errno = e;
		return -1;
	}
	return 0;
}

int clock_nanosleep(clockid_t clockid, int flags, const struct timespec *req, struct timespec *rem) {
	__ensure(clockid == CLOCK_REALTIME || clockid == CLOCK_MONOTONIC);

	if (flags & TIMER_ABSTIME) {
		time_t secs = 0;
		long nanos = 0;
		if(int e = mlibc::sysdep<ClockGet>(clockid, &secs, &nanos); e) {
			errno = e;
			return -1;
		}

		struct timespec relativeTime;

		if (secs > req->tv_sec)
			return 0;
		else if (secs == req->tv_sec && nanos >= req->tv_nsec)
			return 0;
		else {
			relativeTime.tv_sec = req->tv_sec - secs;
			relativeTime.tv_nsec = req->tv_nsec - nanos;
			if (relativeTime.tv_nsec < 0) {
				relativeTime.tv_sec -= 1;
				relativeTime.tv_nsec += 1e9;
			}
		}

		return nanosleep(&relativeTime, rem);
	}

	return nanosleep(req, rem);
}

int clock_settime(clockid_t clock, const struct timespec *time) {
	if(int e = mlibc::sysdep_or_enosys<ClockSet>(clock, time->tv_sec, time->tv_nsec); e) {
		errno = e;
		return -1;
	}
	return 0;
}

time_t time(time_t *out) {
	time_t secs;
	long nanos;
	if(int e = mlibc::sysdep<ClockGet>(CLOCK_REALTIME, &secs, &nanos); e) {
		errno = e;
		return (time_t)-1;
	}
	if(out)
		*out = secs;
	return secs;
}

struct tm *gmtime_r(const time_t *unix_gmt, struct tm *res) {
	if (!fill_tm(*unix_gmt, 0, false, __utc, res)) {
		errno = EOVERFLOW;
		return nullptr;
	}
	return res;
}

struct tm *localtime_r(const time_t *unix_gmt, struct tm *res) {
	frg::unique_lock<FutexLock> lock(__time_lock);
	do_tzset(false);
	const TzType &type = zone_type(*curZone, *unix_gmt);
	if (!fill_tm(*unix_gmt, type.utoff, type.isdst, type.abbr, res)) {
		errno = EOVERFLOW;
		return nullptr;
	}
	return res;
}


// This implementation of asctime_r is taken from sortix
char *asctime_r(const struct tm *tm, char *buf) {
	static char weekday_names[7][4] =
		{ "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
	static char month_names[12][4] =
		{ "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct",
		  "Nov", "Dec" };
	sprintf(buf, "%.3s %.3s%3d %.2d:%.2d:%.2d %d\n",
				 weekday_names[tm->tm_wday],
				 month_names[tm->tm_mon],
				 tm->tm_mday,
				 tm->tm_hour,
				 tm->tm_min,
				 tm->tm_sec,
				 tm->tm_year + 1900);
	return buf;
}

char *ctime_r(const time_t *clock, char *buf) {
	struct tm tm;
	if (!localtime_r(clock, &tm))
		return nullptr;
	return asctime_r(&tm, buf);
}

// The local time tm's fields name (normalized as in timegm), as an
// instant. Where the clocks went back it is the one tm_isdst asks for,
// the earlier if it is negative; where they went forward, a time in the
// gap is read with the offset before it (tm_isdst negative) or the one
// tm_isdst asks for, so 02:30 becomes 03:30 when an hour is skipped at
// 02:00. A tm_isdst that names the other kind than the time's is read as
// that kind's offset, so the result moves by the difference.
time_t mktime(struct tm *tm) {
	frg::unique_lock<FutexLock> lock(__time_lock);
	do_tzset(true);
	const TzZone &z = *curZone;
	time_t local;
	if (!tm_seconds(tm, &local)) {
		errno = EOVERFLOW;
		return -1;
	}

	// The types in effect within two days either side.
	const TzType *cands[16];
	int ncands = 0;
	for (int k = -4; k <= 4; k++) {
		time_t probe;
		if (__builtin_add_overflow(local, static_cast<time_t>(k) * 43200, &probe))
			continue;
		const TzType *t = &zone_type(z, probe);
		bool seen = false;
		for (int i = 0; i < ncands; i++)
			seen |= cands[i]->utoff == t->utoff && cands[i]->isdst == t->isdst;
		if (!seen)
			cands[ncands++] = t;
	}
	if (ncands == 0) {
		errno = EOVERFLOW;
		return -1;
	}

	// The instants whose local time it is.
	time_t found[16];
	const TzType *foundType[16];
	int nfound = 0;
	for (int i = 0; i < ncands; i++) {
		time_t t;
		if (__builtin_sub_overflow(local, cands[i]->utoff, &t))
			continue;
		const TzType &at = zone_type(z, t);
		if (at.utoff != cands[i]->utoff)
			continue;
		bool seen = false;
		for (int j = 0; j < nfound; j++)
			seen |= found[j] == t;
		if (!seen) {
			found[nfound] = t;
			foundType[nfound++] = &at;
		}
	}

	bool have = false;
	time_t result = 0;
	// A time in a gap, unless tm_isdst says otherwise, is standard time's.
	int want = tm->tm_isdst < 0 && nfound == 0 ? 0 : tm->tm_isdst;
	// One of the kind asked for (any if it is negative), the earliest.
	for (int i = 0; i < nfound; i++) {
		if (want >= 0 && foundType[i]->isdst != (want > 0))
			continue;
		if (!have || found[i] < result) {
			result = found[i];
			have = true;
		}
	}
	// Otherwise read with an offset of the kind asked for, nearest first.
	if (!have && want >= 0) {
		for (int i = 0; i < ncands && !have; i++)
			if (cands[i]->isdst == (want > 0) && !__builtin_sub_overflow(local,
					cands[i]->utoff, &result))
				have = true;
	}
	if (!have && want >= 0) {
		const TzType *k = kind_near(z, local - cands[0]->utoff, want > 0);
		if (k && !__builtin_sub_overflow(local, k->utoff, &result))
			have = true;
	}
	if (!have && nfound > 0) {
		result = found[0];
		have = true;
	}
	// Still nothing (no standard time near): the offset before it.
	if (!have) {
		const TzType &before = zone_type(z, local - cands[0]->utoff - 2 * secsPerDay);
		if (!__builtin_sub_overflow(local, before.utoff, &result))
			have = true;
	}
	if (!have) {
		errno = EOVERFLOW;
		return -1;
	}

	const TzType &type = zone_type(z, result);
	struct tm out;
	if (!fill_tm(result, type.utoff, type.isdst, type.abbr, &out)) {
		errno = EOVERFLOW;
		return -1;
	}
	*tm = out;
	return result;
}

time_t timelocal(struct tm *tm) {
	return mktime(tm);
}

// The fields may be out of their ranges (C's mktime): months are folded into
// years before the calendar is consulted, days, hours, minutes and seconds
// simply add up, and the normalised time is written back to *tm, with
// tm_wday and tm_yday.
time_t timegm(struct tm *tm) {
	time_t secs;
	struct tm out;
	if (!tm_seconds(tm, &secs) || !fill_tm(secs, 0, false, __utc, &out)) {
		errno = EOVERFLOW;
		return -1;
	}
	*tm = out;
	return secs;
}
