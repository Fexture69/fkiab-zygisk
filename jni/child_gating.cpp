#include "child_gating.h"

#include "log.h"

void enable_child_gating(child_gating_config const &cfg) {
    LOGI("child gating requested (mode=%s) but unsupported in this build; ignoring",
         cfg.mode.c_str());
}
