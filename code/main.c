#include <enDjinn/enj_enDjinn.h>
#include <mortarlity/modes/intro.h>
#include <mortarlity/modes/title_screen.h>
#include <mortarlity/game/player.h>
#include <mortarlity/sfx/sounds.h>

int main(__unused int argc, __unused char** argv) {

  player_setup_colors();

  enj_state_init_defaults();
  // AICAflow loads its own firmware onto the AICA (sfx_init): KOS's sound
  // driver is not loaded first.
  enj_state_get()->flags.no_snd_init = 1;
  enj_state_soft_reset_set((ENJ_BUTTON_DOWN << (8 << 1)) | ENJ_BUTTON_DOWN);
  enj_state_startup();
#ifdef APDS_NO_INTRO
  sfx_init();
#else
  /* The intro needs sound RAM for its music: the effects load after it. */
  sfx_driver_init();
#endif


  enj_mode_t titlescreen = {
      .name = "Title Screen",
      .on_activation_fn = NULL,
      .mode_updater = title_screen_updater,
      .data = NULL,
      .no_soft_reset = 0,
  };

#ifdef APDS_NO_INTRO
  enj_mode_push(&titlescreen);
#else
  enj_mode_push(intro_mode_get(&titlescreen));
#endif
  enj_state_run();
  sfx_shutdown();
  return 0;
}
