#ifndef SB_LOGSEAL_H
#define SB_LOGSEAL_H
#include <stddef.h>
char *logscrub_line(const char *line);
char *logscrub_share(const char *text);
int   logseal_code(char out[5]);
size_t logseal_unb64(const char *s, unsigned char *out, size_t cap);
char *logseal_seal(const char *code, const unsigned char devPub[65], const char *text, size_t len);
#endif
