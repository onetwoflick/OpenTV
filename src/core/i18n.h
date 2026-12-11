#ifndef OTV_I18N_H
#define OTV_I18N_H

static inline const char *T(const char *s) { return s ? s : ""; }
static inline unsigned i18n_gen(void) { return 0; }
static inline int i18n_rtl(void) { return 0; }
static inline const char *i18n_lang(void) { return "en"; }
static inline void i18n_init(void) {}

#endif
