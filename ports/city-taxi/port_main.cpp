// Wii U entry point for Pastel Taxi: sets up the kit, then runs the unmodified game.
#include "wiiukit.h"
#include <cstdio>
#include <string>
#include <vector>

int taxi_main(int argc, char **argv);

int main(int, char **) {
    wk_init("pastel-taxi");
    wk_pads_any(); // GamePad, Pro Controller, ...: whichever is used drives the game
#ifdef TAXI_SCRIPT
    static char a0[] = "taxi", a1[] = "--script", a2[] = TAXI_SCRIPT;
    char *args[] = {a0, a1, a2, nullptr};
    int rc = taxi_main(3, args);
#else
    // Extra command-line flags (benchmarks, --prof, --hour...) from a content file
    // `taxi-args`, which `wiiu remote push` can update without taking the card out.
    std::vector<std::string> words{"taxi"};
    if (FILE *f = fopen(wk_data_path("taxi-args"), "r")) {
        char w[256];
        while (fscanf(f, "%255s", w) == 1) words.push_back(w);
        fclose(f);
        std::string line;
        for (size_t i = 1; i < words.size(); i++) line += " " + words[i];
        wk_log("taxi-args:%s", line.c_str());
    }
    std::vector<char *> args;
    for (std::string &w : words) args.push_back(&w[0]);
    args.push_back(nullptr);
    int rc = taxi_main((int)words.size(), args.data());
#endif
    wk_shutdown();
    return rc;
}
