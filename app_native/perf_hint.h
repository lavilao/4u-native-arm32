// Android performance hints (perf_hint.c): one ADPF session for the threads the frame rate rests on, its target the
// frame period at the FPS cap, each presented frame's work reported to it.
#pragma once
#ifdef __cplusplus
extern "C" {
#endif
enum { PERF_GAME, PERF_RENDER, PERF_SUBMIT };
void perf_hint_thread(int role);  // the calling thread is that one
void perf_hint_frame(void);       // a frame was presented (the presenting thread, once per frame)
void perf_hint_set_fps(float fps);  // the FPS cap (mh4u.ini's fps)
// (v11) the heat limit (heat_limit.txt, the settings' Heat limit): 1 high, a device with a fan: never the efficient cores,
// the target a shorter share of the frame (the clocks raised sooner); (1.2) 2 none, No limit: the same with the shortest
// share. 0 normal, as the app comes
void perf_hint_set_heat_limit(int level);
void perf_mem_report(void);       // the process's memory, to the log
#ifdef __cplusplus
}
#endif
