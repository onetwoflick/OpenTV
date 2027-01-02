#ifndef OTV_PLAYER_H
#define OTV_PLAYER_H

#include "core/xtream.h"

void player_play_indexed(const OtvItem *item, const OtvItem *source, const int *indices, int count, int pos);
void player_play_item(const OtvItem *item, const OtvItem *lineup, int lineupCount, int lineupIdx);
void player_play_item_at(const OtvItem *item, const OtvItem *lineup, int lineupCount, int lineupIdx, double startSec);
void player_play_from_cw(const OtvItem *item, double startSec);
void player_play_episode(const char *seriesTitle, const OtvEpisode *ep, const char *posterUrl);
void player_play_episode_list(const char *seriesTitle, const OtvEpisode *eps, int count, int idx, const char *posterUrl);
void player_set_series_id(long seriesId);
void player_set_stremio_context(const char *stremioId, const char *bingeGroup);
void player_close(void);
void player_checkpoint(void);

int  player_is_open(void);
int  player_is_idle(void);
int  player_is_live_transparent(void);

int  player_key(int k);
void player_text(const char *utf8);
void player_tick(float dt);
void player_draw(void);

#endif
