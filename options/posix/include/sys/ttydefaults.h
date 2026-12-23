
#ifndef _SYS_TTYDEFAULTS_H
#define _SYS_TTYDEFAULTS_H

/*
 * Belka: the kernel's own defaults (kern/tty.c), 8 bits and UTF-8, in
 * place of musl's (7 bits with parity, ISTRIP), which stty sane set.
 */
#define TTYDEF_IFLAG (BRKINT | ICRNL | IXON | IMAXBEL | IUTF8)
#define TTYDEF_OFLAG (OPOST | ONLCR)
#define TTYDEF_LFLAG (ISIG | ICANON | ECHO | ECHOE | ECHOK | IEXTEN | ECHOCTL | ECHOKE)
#define TTYDEF_CFLAG (CREAD | CS8 | HUPCL)
#define TTYDEF_SPEED (B38400)

#define CTRL(x) ((x) & 037)
#define CEOF CTRL('d')

#define CEOL '\0'
#define CEOL2 '\0'
#define CSTATUS '\0'

#define CERASE 0177
#define CINTR CTRL('c')
#define CKILL CTRL('u')
#define CMIN 1
#define CQUIT 034
#define CSUSP CTRL('z')
#define CTIME 0
#define CDSUSP CTRL('y')
#define CSTART CTRL('q')
#define CSTOP CTRL('s')
#define CLNEXT CTRL('v')
#define CDISCARD CTRL('o')
#define CWERASE CTRL('w')
#define CREPRINT CTRL('r')
#define CEOT CEOF
#define CBRK CEOL
#define CRPRNT CREPRINT
#define CFLUSH CDISCARD

#endif /* _SYS_TTYDEFAULTS_H */
