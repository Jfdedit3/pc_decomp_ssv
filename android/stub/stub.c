/* Placeholder only: never a game runtime. */
#include <jni.h>
#include <android/log.h>
JNIEXPORT void JNICALL Java_org_splitsecond_port_GameActivity_nativeSurface(JNIEnv *env, jobject self, jobject surface) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativeSurface"); }
JNIEXPORT jint JNICALL Java_org_splitsecond_port_GameActivity_nativeStart(JNIEnv *env, jobject self, jstring game, jstring images, jstring userdata, jobject assets, jboolean crashTest, jint renderScale) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativeStart"); return 0; }
JNIEXPORT jint JNICALL Java_org_splitsecond_port_GameActivity_nativeStatus(JNIEnv *env, jobject self) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativeStatus"); return 0; }
JNIEXPORT jstring JNICALL Java_org_splitsecond_port_GameActivity_nativeRendererFailure(JNIEnv *env, jobject self) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativeRendererFailure"); return 0; }
JNIEXPORT void JNICALL Java_org_splitsecond_port_GameActivity_nativeHudEnabled(JNIEnv *env, jobject self, jboolean enabled) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativeHudEnabled"); }
JNIEXPORT jlong JNICALL Java_org_splitsecond_port_GameActivity_nativeFrameTimes(JNIEnv *env, jobject self, jintArray intervalsUs) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativeFrameTimes"); return 0; }
JNIEXPORT jstring JNICALL Java_org_splitsecond_port_GameActivity_nativeGpuStrings(JNIEnv *env, jobject self) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativeGpuStrings"); return 0; }
JNIEXPORT jfloat JNICALL Java_org_splitsecond_port_GameActivity_nativeGameFpsLimit(JNIEnv *env, jobject self) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativeGameFpsLimit"); return 60; }
JNIEXPORT void JNICALL Java_org_splitsecond_port_GameActivity_nativePause(JNIEnv *env, jobject self, jboolean paused) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativePause"); }
JNIEXPORT void JNICALL Java_org_splitsecond_port_GameActivity_nativeKey(JNIEnv *env, jobject self, jint vk, jboolean down) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativeKey"); }
JNIEXPORT void JNICALL Java_org_splitsecond_port_GameActivity_nativeText(JNIEnv *env, jobject self, jstring text) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativeText"); }
JNIEXPORT void JNICALL Java_org_splitsecond_port_GameActivity_nativeDelete(JNIEnv *env, jobject self) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativeDelete"); }
JNIEXPORT void JNICALL Java_org_splitsecond_port_GameActivity_nativeButton(JNIEnv *env, jobject self, jboolean down) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativeButton"); }
JNIEXPORT void JNICALL Java_org_splitsecond_port_GameActivity_nativeRightButton(JNIEnv *env, jobject self, jboolean down) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativeRightButton"); }
JNIEXPORT void JNICALL Java_org_splitsecond_port_GameActivity_nativeMouseButton(JNIEnv *env, jobject self, jint button, jboolean down) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativeMouseButton"); }
JNIEXPORT jboolean JNICALL Java_org_splitsecond_port_GameActivity_nativeProfileHit(JNIEnv *env, jobject self, jfloat x, jfloat y) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativeProfileHit"); return 0; }
JNIEXPORT void JNICALL Java_org_splitsecond_port_GameActivity_nativePlayerName(JNIEnv *env, jobject self, jbyteArray utf8) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativePlayerName"); }
JNIEXPORT jbyteArray JNICALL Java_org_splitsecond_port_GameActivity_nativePlayerNameGet(JNIEnv *env, jobject self) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativePlayerNameGet"); return 0; }
JNIEXPORT void JNICALL Java_org_splitsecond_port_GameActivity_nativeWheel(JNIEnv *env, jobject self, jint delta) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativeWheel"); }
JNIEXPORT jboolean JNICALL Java_org_splitsecond_port_GameActivity_nativeMenuScroll(JNIEnv *env, jobject self, jint steps) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativeMenuScroll"); return 0; }
JNIEXPORT void JNICALL Java_org_splitsecond_port_GameActivity_nativeUiScale(JNIEnv *env, jobject self, jint percent) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativeUiScale"); }
JNIEXPORT void JNICALL Java_org_splitsecond_port_GameActivity_nativeLanguage(JNIEnv *env, jobject self, jstring language) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativeLanguage"); }
JNIEXPORT jboolean JNICALL Java_org_splitsecond_port_GameActivity_nativeRaceMenuSelect(JNIEnv *env, jobject self, jfloat x, jfloat y) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativeRaceMenuSelect"); return 0; }
JNIEXPORT jfloatArray JNICALL Java_org_splitsecond_port_GameActivity_nativeSettingsEntry(JNIEnv *env, jobject self) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativeSettingsEntry"); return 0; }
JNIEXPORT void JNICALL Java_org_splitsecond_port_GameActivity_nativeSettingsCaption(JNIEnv *env, jobject self, jstring text) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativeSettingsCaption"); }
JNIEXPORT void JNICALL Java_org_splitsecond_port_GameActivity_nativeAspectCorrection(JNIEnv *env, jobject self, jboolean enabled) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativeAspectCorrection"); }
JNIEXPORT void JNICALL Java_org_splitsecond_port_GameActivity_nativeInstantSteering(JNIEnv *env, jobject self, jboolean enabled) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativeInstantSteering"); }
JNIEXPORT void JNICALL Java_org_splitsecond_port_GameActivity_nativeSteeringDigital(JNIEnv *env, jobject self, jboolean digital) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativeSteeringDigital"); }
JNIEXPORT jint JNICALL Java_org_splitsecond_port_GameActivity_nativeRumble(JNIEnv *env, jobject self, jboolean clear) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativeRumble"); return 0; }
JNIEXPORT void JNICALL Java_org_splitsecond_port_GameActivity_nativeUpscaler(JNIEnv *env, jobject self, jint mode) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativeUpscaler"); }
JNIEXPORT jint JNICALL Java_org_splitsecond_port_GameActivity_nativeUpscalerStatus(JNIEnv *env, jobject self) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativeUpscalerStatus"); return 0; }
JNIEXPORT jint JNICALL Java_org_splitsecond_port_GameActivity_nativeMenuControl(JNIEnv *env, jobject self, jfloat x, jfloat y) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativeMenuControl"); return 0; }
JNIEXPORT jboolean JNICALL Java_org_splitsecond_port_GameActivity_nativeMenuOption(JNIEnv *env, jobject self, jint direction) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativeMenuOption"); return 0; }
JNIEXPORT jboolean JNICALL Java_org_splitsecond_port_GameActivity_nativePointer(JNIEnv *env, jobject self, jfloat x, jfloat y, jboolean relative) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativePointer"); return 0; }
JNIEXPORT jint JNICALL Java_org_splitsecond_port_GameActivity_nativeConfigure(JNIEnv *env, jobject self, jfloat fps) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativeConfigure"); return 0; }
JNIEXPORT void JNICALL Java_org_splitsecond_port_GameActivity_nativeDisplayRates(JNIEnv *env, jobject self, jfloatArray rates, jfloat selected) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativeDisplayRates"); }
JNIEXPORT jint JNICALL Java_org_splitsecond_port_GameActivity_nativeRefreshRequest(JNIEnv *env, jobject self) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativeRefreshRequest"); return 0; }
JNIEXPORT jboolean JNICALL Java_org_splitsecond_port_GameActivity_nativeLauncherClick(JNIEnv *env, jobject self) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativeLauncherClick"); return 0; }
JNIEXPORT void JNICALL Java_org_splitsecond_port_GameActivity_nativeDrive(JNIEnv *env, jobject self, jfloat steer, jfloat throttle, jfloat brake) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativeDrive"); }
JNIEXPORT void JNICALL Java_org_splitsecond_port_GameActivity_nativeHorizon(JNIEnv *env, jobject self, jfloat degrees) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativeHorizon"); }
JNIEXPORT void JNICALL Java_org_splitsecond_port_GameActivity_nativeDriving(JNIEnv *env, jobject self, jboolean active) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativeDriving"); }
JNIEXPORT void JNICALL Java_org_splitsecond_port_GameActivity_nativeGamepad(JNIEnv *env, jobject self, jint mask, jboolean down) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativeGamepad"); }
JNIEXPORT void JNICALL Java_org_splitsecond_port_GameActivity_nativeController(JNIEnv *env, jobject self, jint buttons, jfloat leftX, jfloat leftY, jfloat rightX, jfloat rightY, jfloat leftTrigger, jfloat rightTrigger) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativeController"); }
JNIEXPORT void JNICALL Java_org_splitsecond_port_GameActivity_nativeTouchMode(JNIEnv *env, jobject self, jboolean touch) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativeTouchMode"); }
JNIEXPORT jint JNICALL Java_org_splitsecond_port_GameActivity_nativeUiScene(JNIEnv *env, jobject self) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativeUiScene"); return 0; }
JNIEXPORT jboolean JNICALL Java_org_splitsecond_port_GameActivity_nativeRaceCountdown(JNIEnv *env, jobject self) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativeRaceCountdown"); return 0; }
JNIEXPORT void JNICALL Java_org_splitsecond_port_GameActivity_nativeTouchHud(JNIEnv *env, jobject self, jboolean active) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativeTouchHud"); }
JNIEXPORT void JNICALL Java_org_splitsecond_port_GameActivity_nativeWeaponHud(JNIEnv *env, jobject self, jint mask, jfloatArray anchors) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativeWeaponHud"); }
JNIEXPORT jint JNICALL Java_org_splitsecond_port_GameActivity_nativeHudHit(JNIEnv *env, jobject self, jfloat x, jfloat y) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativeHudHit"); return 0; }
JNIEXPORT jint JNICALL Java_org_splitsecond_port_GameActivity_nativeRaceWeapons(JNIEnv *env, jobject self) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativeRaceWeapons"); return 0; }
JNIEXPORT jint JNICALL Java_org_splitsecond_port_GameActivity_nativeReplayState(JNIEnv *env, jobject self) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativeReplayState"); return 0; }
JNIEXPORT jboolean JNICALL Java_org_splitsecond_port_GameActivity_nativeReplaySelect(JNIEnv *env, jobject self, jint item) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativeReplaySelect"); return 0; }
JNIEXPORT jint JNICALL Java_org_splitsecond_port_GameActivity_nativeReplayPoint(JNIEnv *env, jobject self, jfloat x, jfloat y) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativeReplayPoint"); return 0; }
JNIEXPORT jboolean JNICALL Java_org_splitsecond_port_GameActivity_nativeEditorTransform(JNIEnv *env, jobject self, jfloat dx, jfloat dy, jfloat scale, jfloat x, jfloat y) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativeEditorTransform"); return 0; }
JNIEXPORT jboolean JNICALL Java_org_splitsecond_port_GameActivity_nativeTextEditorWanted(JNIEnv *env, jobject self) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativeTextEditorWanted"); return 0; }
JNIEXPORT jlong JNICALL Java_org_splitsecond_port_GameActivity_nativeUiFrame(JNIEnv *env, jobject self) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativeUiFrame"); return 0; }
JNIEXPORT void JNICALL Java_org_splitsecond_port_GameActivity_nativeTextEditorClose(JNIEnv *env, jobject self) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativeTextEditorClose"); }
JNIEXPORT void JNICALL Java_org_splitsecond_port_GameActivity_nativeCancelInput(JNIEnv *env, jobject self) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativeCancelInput"); }
JNIEXPORT jbyteArray JNICALL Java_org_splitsecond_port_SplitSecondTextureBackend_nativeConvert(JNIEnv *env, jobject self, jbyteArray data, jint format) { __android_log_print(ANDROID_LOG_INFO, "SplitSecond", "stub: nativeConvert"); return 0; }

JNIEXPORT void JNICALL Java_org_splitsecond_port_GameActivity_nativeCheats(JNIEnv *env, jclass type, jboolean power, jint speed, jboolean rivals, jboolean unlock) { (void)env; (void)type; (void)power; (void)speed; (void)rivals; (void)unlock; }

JNIEXPORT void JNICALL Java_org_splitsecond_port_GameActivity_nativeClose(JNIEnv *env, jclass type, jboolean immediate) { (void)env; (void)type; (void)immediate; }
