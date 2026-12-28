#include "ss_online.h"
#include <jni.h>
#include "host.h"

JNIEXPORT void JNICALL Java_org_splitsecond_port_GameActivity_nativeOnline(JNIEnv *env,jclass cls,
        jboolean enabled,jstring server,jstring name,jstring relay,jstring private_dir)
{
    (void)cls;
    if(!enabled || ss_online_enabled()) return;
    if(!server || !name || !relay || !private_dir) return;
    const char *s=(*env)->GetStringUTFChars(env,server,NULL);
    const char *n=(*env)->GetStringUTFChars(env,name,NULL);
    const char *r=(*env)->GetStringUTFChars(env,relay,NULL);
    const char *p=(*env)->GetStringUTFChars(env,private_dir,NULL);
    if(s && n && r && p && !ss_online_configure(1,s,n,r,p))
        void_log("[online] configuration unavailable; online remains off");
    if(s) (*env)->ReleaseStringUTFChars(env,server,s);
    if(n) (*env)->ReleaseStringUTFChars(env,name,n);
    if(r) (*env)->ReleaseStringUTFChars(env,relay,r);
    if(p) (*env)->ReleaseStringUTFChars(env,private_dir,p);
}
JNIEXPORT jint JNICALL Java_org_splitsecond_port_GameActivity_nativeOnlineNotice(JNIEnv *env,jclass cls)
{ (void)env; (void)cls; return (jint)ss_online_notice(); }
