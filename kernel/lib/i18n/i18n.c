#include "i18n.h"
#include "../sysconfig/sysconf.h"
int i18n_is_ru(void){ return sysconf_lang_ru(); }
const char *i18n_t(const char *en, const char *ru){ return i18n_is_ru() ? (ru?ru:en) : (en?en:ru); }
