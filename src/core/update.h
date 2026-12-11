#ifndef OTV_UPDATE_H
#define OTV_UPDATE_H

typedef enum {
  UPD_IDLE = 0,
  UPD_CHECKING,
  UPD_NONE,
  UPD_AVAIL,
  UPD_DOWNLOADING,
  UPD_ERROR
} UpdState;

void update_init(void);
void update_check(int manual);
void update_start_install(void);
void update_cancel(void);
void update_dismiss(void);

UpdState    update_state(void);
const char *update_channel(void);
void        update_set_channel(const char *ch); /* "beta" or "stable" */
const char *update_current_ver(void);
const char *update_current(void);
int         update_current_code(void);
const char *update_avail_ver(void);
const char *update_avail_notes(void);
const char *update_status_msg(void);
int         update_progress_pct(void);

#endif
