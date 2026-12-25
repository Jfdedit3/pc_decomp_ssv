/* JNI for org.splitsecond.port.SplitSecondTextureBackend (the launcher's texture card). */
#include <jni.h>

#include "sstexconv.h"

namespace {

struct Utf {
    JNIEnv *env;
    jstring text;
    const char *chars;
    Utf(JNIEnv *e, jstring t) : env(e), text(t), chars(t ? e->GetStringUTFChars(t, nullptr) : nullptr) {}
    ~Utf() { if (chars) env->ReleaseStringUTFChars(text, chars); }
    Utf(const Utf &) = delete;
    Utf &operator=(const Utf &) = delete;
};

jlongArray longs(JNIEnv *env, const jlong *values, jsize count)
{
    jlongArray out = env->NewLongArray(count);
    if (out) env->SetLongArrayRegion(out, 0, count, values);
    return out;
}

}  // namespace

extern "C" {

/* {bytes still to write, converted levels, size of the converted file, 1 complete}; null: see nativeMessage. */
JNIEXPORT jlongArray JNICALL Java_org_splitsecond_port_SplitSecondTextureBackend_nativeScan(JNIEnv *env, jclass, jstring game, jstring cache,
                                                                                            jstring index, jint fd)
{
    Utf folder(env, game), output(env, cache), mount(env, index);
    sstexconv_status s;
    if (sstexconv_scan(folder.chars, output.chars, mount.chars, fd, &s)) return nullptr;
    /* A conversion of other archives than these: it is replaced, so it counts as none. */
    jlong values[] = {s.needed, s.stale ? 0 : s.converted_levels, s.stale ? 0 : s.converted_bytes, s.complete};
    return longs(env, values, 4);
}

JNIEXPORT jint JNICALL Java_org_splitsecond_port_SplitSecondTextureBackend_nativeConvert(JNIEnv *env, jclass, jstring game, jstring cache,
                                                                                         jstring index, jint fd, jint threads)
{
    Utf folder(env, game), output(env, cache), mount(env, index);
    return sstexconv_convert(folder.chars, output.chars, mount.chars, fd, threads);
}

JNIEXPORT jint JNICALL Java_org_splitsecond_port_SplitSecondTextureBackend_nativeRemove(JNIEnv *env, jclass, jstring cache)
{
    Utf output(env, cache);
    return output.chars ? sstexconv_remove(output.chars) : -1;
}

JNIEXPORT void JNICALL Java_org_splitsecond_port_SplitSecondTextureBackend_nativeCancel(JNIEnv *, jclass) { sstexconv_cancel(); }

/* {bytes done, bytes in all, levels, storage a failed conversion needs}. */
JNIEXPORT jlongArray JNICALL Java_org_splitsecond_port_SplitSecondTextureBackend_nativeProgress(JNIEnv *env, jclass)
{
    sstexconv_progress p;
    sstexconv_get_progress(&p);
    jlong values[] = {p.bytes_done, p.bytes_total, p.levels, p.needed};
    return longs(env, values, 4);
}

JNIEXPORT jstring JNICALL Java_org_splitsecond_port_SplitSecondTextureBackend_nativeMessage(JNIEnv *env, jclass)
{
    sstexconv_progress p;
    sstexconv_get_progress(&p);
    return env->NewStringUTF(p.message);
}

}  // extern "C"
