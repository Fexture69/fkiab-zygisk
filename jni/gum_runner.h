#ifndef GUMJS_GUM_RUNNER_H
#define GUMJS_GUM_RUNNER_H

void gum_set_package(const char *pkg);
void gum_run_sync();
// Step-2 entry: called from the Instrumentation.callApplicationOnCreate
// callback (app main thread, before app onCreate). Claims gum ownership with
// priority over the worker; if the worker already claimed (cb came too late),
// returns without doing anything.
void gum_run_sync_oncreate();
void gum_start_thread_sanitizer();

#endif  // GUMJS_GUM_RUNNER_H
