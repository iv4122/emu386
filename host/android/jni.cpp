#include <jni.h>

#include "probe_report.h"

namespace {
jstring str(JNIEnv* env, const std::string& s) { return env->NewStringUTF(s.c_str()); }
}

extern "C" {
JNIEXPORT jstring JNICALL Java_org_emu386_app_Native_device(JNIEnv* env, jobject) { return str(env, emu::device_json()); }
JNIEXPORT jstring JNICALL Java_org_emu386_app_Native_jitMemory(JNIEnv* env, jobject) { return str(env, emu::jitmem_json()); }
JNIEXPORT jstring JNICALL Java_org_emu386_app_Native_bench(JNIEnv* env, jobject, jdouble seconds) { return str(env, emu::bench_json(seconds)); }
JNIEXPORT jboolean JNICALL Java_org_emu386_app_Native_pinToFastestCore(JNIEnv*, jobject) { return emu::pin_to_core(emu::fastest_core()); }
}
