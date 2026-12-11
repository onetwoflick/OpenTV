#include "core/applog.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char logDir[512];

void applog_start(const char *dataDir) {
  if (dataDir) snprintf(logDir, sizeof logDir, "%s", dataDir);
}

char *applog_bundle(void) {
  return strdup("OpenTV 3.0 Native Log\n");
}

int applog_share_start(void) { return 0; }
void applog_share_about(const char *reason, const char *screen) { (void)reason; (void)screen; }
void applog_share_note(const char *note) { (void)note; }
int applog_share_state(char *out, size_t cap) {
  if (out && cap) snprintf(out, cap, "off");
  return -1;
}
void applog_os_label(char *out, size_t cap) {
  if (out && cap) snprintf(out, cap, "Android TV");
}
void applog_heartbeat(int front) { (void)front; }
void applog_line(const char *line) {
  if (line && *line) fprintf(stderr, "%s\n", line);
}
