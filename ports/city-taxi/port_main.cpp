// Wii U entry point for Pastel Taxi: sets up the kit, then runs the unmodified game.
#include "wiiukit.h"

int taxi_main(int argc, char **argv);

int main(int, char **) {
    wk_init("pastel-taxi");
    wk_pads_any(); // GamePad, Pro Controller, ...: whichever is used drives the game
#ifdef TAXI_SCRIPT
    static char a0[] = "taxi", a1[] = "--script", a2[] = TAXI_SCRIPT;
    char *args[] = {a0, a1, a2, nullptr};
    int rc = taxi_main(3, args);
#else
    static char a0[] = "taxi";
    char *args[] = {a0, nullptr};
    int rc = taxi_main(1, args);
#endif
    wk_shutdown();
    return rc;
}
