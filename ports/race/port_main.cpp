// Wii U entry point for Low Poly Race: sets up the kit, then runs the unmodified game.
#include <cstdlib>
#include <cstring>
#include <vector>

#include "wiiukit.h"
#include <cstdio>
#ifdef RACE_BENCH
#include <string>
#include "bench.h"
#endif

int race_main(int argc, char **argv);

#include <coreinit/memdefaultheap.h>
#include <coreinit/time.h>
// What the heap costs (save/env.txt: LPR_HEAP_STATS=1): every allocation and release timed and counted, the
// totals given to the game's load report through lprHeapReport()
static void *(*realAlloc)(uint32_t, int32_t);
static void (*realFree)(void *);
static volatile uint32_t heapAllocs, heapFrees;
static volatile int64_t heapTicks;
static void *timedAlloc(uint32_t size, int32_t align) {
    OSTime t0 = OSGetSystemTime();
    void *p = realAlloc(size, align);
    heapTicks = heapTicks + (OSGetSystemTime() - t0);
    heapAllocs = heapAllocs + 1;
    return p;
}
static void timedFree(void *p) {
    OSTime t0 = OSGetSystemTime();
    realFree(p);
    heapTicks = heapTicks + (OSGetSystemTime() - t0);
    heapFrees = heapFrees + 1;
}
extern "C" const char *lprHeapReport() {
    static char b[96];
    if (!realAlloc) return "";
    snprintf(b, sizeof b, "heap: %u allocations, %u releases, %.1f s in them", (unsigned)heapAllocs, (unsigned)heapFrees,
             (double)OSTicksToMilliseconds(heapTicks) / 1000.0);
    heapAllocs = 0; heapFrees = 0; heapTicks = 0;
    return b;
}

#include <exception>
namespace trk { extern const char *loadStage; } // the fork: what a track's build was at (terrain_grid.h)
// An exception nobody caught, or abort(): say what and where in the log before the console stops
static void onTerminate() {
    const char *what = "no exception";
    try { if (std::current_exception()) std::rethrow_exception(std::current_exception()); }
    catch (const std::exception &e) { what = e.what(); }
    catch (...) { what = "an exception that is not a std::exception"; }
    wk_log("race: terminate: %s (the track build was at '%s')", what, trk::loadStage);
    abort();
}

int main(int, char **) {
    wk_init("low-poly-race");
    std::set_terminate(onTerminate);
    wk_pads_any(); // GamePad, Pro Controller, ...: whichever is used drives the game
    // The track's build on two cores (the fork: a build thread and one helper, each with its
    // own scratch buffers; main.cpp loadVenue, terrain_grid.h, track.cpp), the third left to
    // the loading screen. save/threads holds another count: 1 builds without the helper.
    setenv("LPR_THREADS", "2", 1);
    if (FILE *f = fopen(wk_save_path("threads"), "r")) {
        char n[8] = "";
        if (fgets(n, sizeof n, f) && atoi(n) > 0) { n[1] = 0; setenv("LPR_THREADS", n, 1); }
        fclose(f);
    }
    static char name[] = "race";
    std::vector<char *> args{name};
#ifdef RACE_ARGS
    static char extra[] = RACE_ARGS; // space-separated flags for test builds
    for (char *t = strtok(extra, " "); t; t = strtok(nullptr, " ")) args.push_back(t);
#endif
    // Settings for a test without a rebuild: save/env.txt, a NAME=VALUE a line (kept until removed)
    if (FILE *f = fopen(wk_save_path("env.txt"), "r")) {
        char line[128];
        while (fgets(line, sizeof line, f)) {
            line[strcspn(line, "\r\n")] = 0;
            if (char *eq = strchr(line, '=')) { *eq = 0; setenv(line, eq + 1, 1); wk_log("race: %s=%s (save/env.txt)", line, eq + 1); }
        }
        fclose(f);
    }
    if (getenv("LPR_HEAP_STATS")) {
        realAlloc = MEMAllocFromDefaultHeapEx; realFree = MEMFreeToDefaultHeap;
        MEMAllocFromDefaultHeapEx = timedAlloc; MEMFreeToDefaultHeap = timedFree;
    }
    // One-shot flags for an unattended test: save/args.txt (`remote put`), read once and removed
    static char fromFile[512];
    if (FILE *f = fopen(wk_save_path("args.txt"), "r")) {
        size_t n = fread(fromFile, 1, sizeof fromFile - 1, f);
        fromFile[n] = 0;
        fclose(f);
        remove(wk_save_path("args.txt"));
        args.resize(1);
        for (char *t = strtok(fromFile, " \r\n"); t; t = strtok(nullptr, " \r\n")) args.push_back(t);
        wk_log("race: flags from save/args.txt (%d)", (int)args.size() - 1);
    }
#ifdef RACE_BENCH
    {   // the fork's timed race, before the game: its report goes to the log (and the remote's `log`)
        char track[64] = "kestrel_park"; int cars = 10; float secs = 30;
        sscanf(RACE_BENCH, "%63s %d %f", track, &cars, &secs);
        auto out = [](const char *s) { wk_log("%s", s); };
        lprBenchMath(out);
        lprBench(wk_data_path((std::string("assets/tracks/") + track + ".track").c_str()), cars, secs, out);
    }
#endif
    int argc = (int)args.size();
    args.push_back(nullptr);
    int rc = race_main(argc, args.data());
    wk_shutdown();
    return rc;
}
