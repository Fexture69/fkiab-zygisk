#ifndef GUMJS_BILLING_H
#define GUMJS_BILLING_H

#include <jni.h>

// Scan the app dexes with DexKit, find every class implementing
// android.content.ServiceConnection (directly or via parents) and every
// declared onServiceConnected(ComponentName, IBinder) method, install
// java_bridge hooks on them and log the connection component names.
// Must be called after JB_init succeeded. Phase 1: log only.
bool billing_init(JNIEnv *env);

#endif  // GUMJS_BILLING_H
