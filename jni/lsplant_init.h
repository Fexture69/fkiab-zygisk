#pragma once
#include <jni.h>

// Initialize the hook runtime (LSPlant). MUST only be called for target
// packages — initializing it for other processes (system_server) corrupts
// ART and bootloops the device.
bool gj_init_lsplant(JNIEnv *env);

// True if the hook runtime initialized successfully in this process.
bool gj_lsplant_ready(void);
