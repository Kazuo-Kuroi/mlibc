#ifndef _SYS_STRLOG_H
#define _SYS_STRLOG_H

/*
 * The STREAMS log driver, as Belka's kernel has it (<sys/strlog.h>
 * there): a log_ctl in the control part and the text in the data part,
 * put to /dev/log or /dev/conslog, and read with getmsg by the logger
 * that registered with I_CONSLOG, I_ERRLOG or I_TRCLOG. The numbers
 * are System V's.
 */

#include <stdint.h>

#define LOGCTL		('L' << 8)
#define I_TRCLOG	(LOGCTL | 1)
#define I_ERRLOG	(LOGCTL | 2)
#define I_CONSLOG	(LOGCTL | 3)

struct log_ctl {
	int16_t mid;
	int16_t sid;
	char level;
	int16_t flags;
	int64_t ltime;
	int64_t ttime;
	int32_t seq_no;
	int32_t pri;
};

#define SL_FATAL	0x01
#define SL_NOTIFY	0x02
#define SL_ERROR	0x04
#define SL_TRACE	0x08
#define SL_CONSOLE	0x10
#define SL_WARN		0x20
#define SL_NOTE		0x40

struct trace_ids {
	int16_t ti_mid;
	int16_t ti_sid;
	char ti_level;
};

#define LOGMSGSZ	1024

#endif /* _SYS_STRLOG_H */
