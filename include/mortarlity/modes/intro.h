#ifndef MODES_INTRO_H
#define MODES_INTRO_H

#include <enDjinn/enj_enDjinn.h>

/* The intro mode: plays the sunrise music over the dawn flight, then loads
 * the sound effects (sfx_init) and sets `after`. START skips it. */
enj_mode_t *intro_mode_get(enj_mode_t *after);

#endif
