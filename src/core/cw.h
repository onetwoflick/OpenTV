#ifndef OTV_CW_H
#define OTV_CW_H

#include "core/xtream.h"

#define CW_MAX 12

typedef struct {
  char   title[192];
  char   logo[384];
  char   streamUrl[OTV_URL_MAX];
  char   category[96];
  char   releaseDate[24];
  double posSec;
  double durSec;
  int    isSeries;
  long   seriesId;
  long   streamId;
} OtvCwItem;

int              cw_count(void);
const OtvCwItem *cw_get(int idx);
const OtvCwItem *cw_find(const char *streamUrl);
void             cw_save(const OtvItem *item, const char *streamUrl, double posSec, double durSec);
void             cw_remove(const char *streamUrl);

#endif
