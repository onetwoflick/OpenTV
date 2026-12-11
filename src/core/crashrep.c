#include "core/crashrep.h"
#include <stdio.h>

void crashrep_snapshot(const char *dataDir, const char *logPath) { (void)dataDir; (void)logPath; }
void crashrep_start(void) {}
void crashrep_tick(void) {}
int  crashrep_asking(void) { return 0; }
void crashrep_answer(int choice) { (void)choice; }
int  crashrep_available(void) { return 0; }
const char *crashrep_logs_url(void) { return ""; }
const char *crashrep_platform(void) { return "androidtv"; }
const char *crashrep_arch(void) { return "arm64"; }
const char *crashrep_form(void) { return "tv"; }
void crashrep_stage(const char *name) { (void)name; }
const char *crashrep_net(void) { return "online"; }
int  crashrep_power_on(void) { return 1; }
void crashrep_power(const char *state) { (void)state; }
void crashrep_ctx(const char *topic, const char *fmt, ...) { (void)topic; (void)fmt; }
void crashrep_set_net(const char *s) { (void)s; }
