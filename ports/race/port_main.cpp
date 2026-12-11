// Wii U entry point for Low Poly Race: sets up the kit, then runs the unmodified game.
#include <cstdlib>
#include <cstring>
#include <vector>

#include "wiiukit.h"

int race_main(int argc, char **argv);

int main(int, char **) {
    wk_init("low-poly-race");
    wk_pads_any(); // GamePad, Pro Controller, ...: whichever is used drives the game
    // One thread for the terrain build: the port compiles the game's thread_local scratch
    // buffers as plain statics (see CMakeLists.txt), which worker threads would share.
    setenv("LPR_THREADS", "1", 1);
    static char name[] = "race";
    std::vector<char *> args{name};
#ifdef RACE_ARGS
    static char extra[] = RACE_ARGS; // space-separated flags for test builds
    for (char *t = strtok(extra, " "); t; t = strtok(nullptr, " ")) args.push_back(t);
#endif
    int argc = (int)args.size();
    args.push_back(nullptr);
    int rc = race_main(argc, args.data());
    wk_shutdown();
    return rc;
}
