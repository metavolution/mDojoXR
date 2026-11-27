#include <cstdlib>
#ifdef __ANDROID__

#include <algorithm>
#include <array>
#include <cstdio>
#include <exception>
#include <string>
#include <string_view>
#include <utility>

#include <android/log.h>
#include <android/native_activity.h>
#include <android_native_app_glue.h>
#include <jni.h>

#include "app/BasicResearchExerciseSelection.h"
#include "app/QuestApp.h"
#include "app/QuestLaunchIntentDecoder.h"
#include "platform/android/QuestAndroidHost.h"
#include "platform/android/QuestRuntimeAssets.h"

namespace {

constexpr const char* kLogTag = "mDojoXR";

void logError(const char* message) {
    __android_log_print(ANDROID_LOG_ERROR, kLogTag, "%s", message);
    std::fprintf(stderr, "[mdojoxr] %s\n", message);
}

void logRunReport(const mdojo::QuestRunReport& report) noexcept {
    // Formatting and IO belong at the platform edge. These calls neither own
    // runtime resources nor decide session termination or process status.
    const int priority = report.exitStatus == 0 ? ANDROID_LOG_INFO : ANDROID_LOG_ERROR;
    __android_log_print(
        priority, kLogTag,
        "Quest terminal: exit=%d active-termination=%s retirement=%s retirement-result=%d "
        "finalization-attempted=%d finalization-completed=%d",
        report.exitStatus,
        report.hasActiveTermination
            ? mdojo::sessionTerminationReasonName(report.activeTermination)
            : "unavailable",
        mdojo::presentationRetirementStatusName(report.retirement.status),
        static_cast<int>(report.retirement.nativeResult),
        static_cast<int>(report.finalizationAttempted),
        static_cast<int>(report.finalizationCompleted));
    if (report.firstFailure.present()) {
        const auto& failure = report.firstFailure;
        __android_log_print(
            ANDROID_LOG_ERROR, kLogTag,
            "Quest first failure: stage=%s result-kind=%s result=%d xr-stage=%u "
            "message=%s detail=%s text-truncated=%d",
            mdojo::operationalFailureStageName(failure.stage),
            mdojo::operationalResultKindName(failure.resultKind),
            static_cast<int>(failure.result),
            static_cast<unsigned>(failure.nativeStage),
            failure.message.data(), failure.detail.data(),
            static_cast<int>(failure.textTruncated));
    }
}

// Startup-only Android Intent boundary: no per-frame JNI and no Java gameplay
// authority. Decoding logic lives in portable `app/QuestLaunchIntentDecoder.h`;
// this file only marshals Android `Intent` extras safely across JNI.
class ScopedLocalJniRef {
public:
    ScopedLocalJniRef(JNIEnv* env, jobject ref) noexcept : m_env(env), m_ref(ref) {}
    ScopedLocalJniRef(const ScopedLocalJniRef&) = delete;
    ScopedLocalJniRef& operator=(const ScopedLocalJniRef&) = delete;
    ~ScopedLocalJniRef() {
        if (m_env != nullptr && m_ref != nullptr) m_env->DeleteLocalRef(m_ref);
    }
    [[nodiscard]] jobject get() const noexcept { return m_ref; }
private:
    JNIEnv* m_env;
    jobject m_ref;
};

struct QuestStringExtraResult {
    bool jniFailed = false;
    bool present = false;
    bool isString = false;
    bool withinMaxBytes = true;
};

template <typename Fn>
[[nodiscard]] QuestStringExtraResult inspectQuestStringExtra(
    JNIEnv& jni, jobject intent, jmethodID hasExtra, jmethodID getStringExtra,
    const char* extraName, std::size_t maxBytes, Fn&& visit) noexcept {
    QuestStringExtraResult status{};
    ScopedLocalJniRef key(&jni, jni.NewStringUTF(extraName));
    if (!key.get() || jni.ExceptionCheck()) {
        status.jniFailed = true;
        return status;
    }
    status.present = jni.CallBooleanMethod(
        intent, hasExtra, static_cast<jstring>(key.get())) == JNI_TRUE;
    if (jni.ExceptionCheck()) {
        status.jniFailed = true;
        return status;
    }
    if (!status.present) {
        visit(false, false, std::string_view{});
        return status;
    }
    ScopedLocalJniRef value(&jni, jni.CallObjectMethod(
        intent, getStringExtra, static_cast<jstring>(key.get())));
    if (jni.ExceptionCheck()) {
        status.jniFailed = true;
        return status;
    }
    if (!value.get()) {
        visit(true, false, std::string_view{});
        return status;
    }
    status.isString = true;
    const auto javaValue = static_cast<jstring>(value.get());
    const jsize length = jni.GetStringUTFLength(javaValue);
    if (jni.ExceptionCheck()) {
        status.jniFailed = true;
        return status;
    }
    if (length < 0 || static_cast<std::size_t>(length) > maxBytes) {
        status.withinMaxBytes = false;
        return status;
    }
    const char* chars = jni.GetStringUTFChars(javaValue, nullptr);
    if (!chars) {
        status.jniFailed = true;
        return status;
    }
    if (jni.ExceptionCheck()) {
        jni.ReleaseStringUTFChars(javaValue, chars);
        status.jniFailed = true;
        return status;
    }
    visit(true, true, std::string_view(chars, static_cast<std::size_t>(length)));
    jni.ReleaseStringUTFChars(javaValue, chars);
    return status;
}

[[nodiscard]] mdojo::QuestLaunchPreferences decodeQuestIntent(JNIEnv& jni,
                                                               jobject activity) noexcept {
    ScopedLocalJniRef activityType(&jni, jni.GetObjectClass(activity));
    if (activityType.get() == nullptr || jni.ExceptionCheck()) {
        return mdojo::failedQuestLaunchPreferences();
    }
    const jmethodID getIntent = jni.GetMethodID(
        static_cast<jclass>(activityType.get()),
        "getIntent", "()Landroid/content/Intent;");
    if (getIntent == nullptr || jni.ExceptionCheck()) {
        return mdojo::failedQuestLaunchPreferences();
    }
    ScopedLocalJniRef intent(&jni, jni.CallObjectMethod(activity, getIntent));
    if (jni.ExceptionCheck()) {
        return mdojo::failedQuestLaunchPreferences();
    }
    if (intent.get() == nullptr) return mdojo::QuestLaunchPreferences{};
    ScopedLocalJniRef intentType(&jni, jni.GetObjectClass(intent.get()));
    if (intentType.get() == nullptr || jni.ExceptionCheck()) {
        return mdojo::failedQuestLaunchPreferences();
    }
    const jmethodID getStringExtra = jni.GetMethodID(
        static_cast<jclass>(intentType.get()),
        "getStringExtra", "(Ljava/lang/String;)Ljava/lang/String;");
    if (getStringExtra == nullptr || jni.ExceptionCheck()) {
        return mdojo::failedQuestLaunchPreferences();
    }
    const jmethodID hasExtra = jni.GetMethodID(
        static_cast<jclass>(intentType.get()), "hasExtra", "(Ljava/lang/String;)Z");
    if (hasExtra == nullptr || jni.ExceptionCheck()) {
        return mdojo::failedQuestLaunchPreferences();
    }

    const auto inspector = [&](const char* extraName, std::size_t maxBytes, auto&& visit) noexcept {
        if (jni.ExceptionCheck()) {
            return mdojo::QuestExtraQueryStatus{.transportFailed = true};
        }
        const auto jniStatus = inspectQuestStringExtra(
            jni, intent.get(), hasExtra, getStringExtra, extraName, maxBytes, visit);
        return mdojo::QuestExtraQueryStatus{
            .transportFailed = jniStatus.jniFailed,
            .present = jniStatus.present,
            .isString = jniStatus.isString,
            .withinMaxBytes = jniStatus.withinMaxBytes,
        };
    };
    return mdojo::decodeQuestLaunchPreferences(inspector);
}

[[nodiscard]] mdojo::QuestLaunchPreferences questLaunchPreferences(
    ANativeActivity* activity) noexcept {
    if (activity == nullptr || activity->vm == nullptr || activity->clazz == nullptr)
        return {};
    JNIEnv* env = nullptr;
    bool attachedHere = false;
    const jint status = activity->vm->GetEnv(
        reinterpret_cast<void**>(&env), JNI_VERSION_1_6);
    if (status == JNI_EDETACHED) {
        if (activity->vm->AttachCurrentThread(&env, nullptr) != JNI_OK)
            return mdojo::failedQuestLaunchPreferences();
        attachedHere = true;
    } else if (status != JNI_OK || env == nullptr) {
        return mdojo::failedQuestLaunchPreferences();
    }
    mdojo::QuestLaunchPreferences result = decodeQuestIntent(*env, activity->clazz);
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        result = mdojo::failedQuestLaunchPreferences(result.automatedTest);
    }
    if (attachedHere) activity->vm->DetachCurrentThread();
    return result;
}

mdojo::QuestAppConfig makeQuestConfig(const mdojo::android::QuestRuntimePaths& paths,
                                     ANativeActivity* activity) {
    mdojo::QuestAppConfig config;
    config.graphics = mdojo::resolveGraphicsQuality(
        mdojo::GraphicsProfile::Mobile, mdojo::GraphicsDetail::High);

    // Device-root policy: immutable runtime resources live under the extracted
    // app-private tree, while session evidence uses a sibling writable folder.
    config.options.enableXR = true;
    // GameModeResolver defaults the standalone Quest root to Basic unless an
    // alternate mode is explicitly requested. `basicGame` is the desktop
    // mouse/keyboard capture switch, so keep it disabled on the XR root.
    config.options.basicGame = false;
    // The headset MVP is intentionally open-ended. Basic defeat is handled by
    // the shared recovery loop rather than terminating the Android activity.
    config.options.basicScoreGoal = 0;
    config.options.assetDir = paths.assetDir;
    config.options.roomAsset = paths.roomAsset;
    config.options.saberAsset = paths.saberAsset;
    config.options.sessionDir = paths.sessionDir;
    const char* internalData = activity ? activity->internalDataPath : nullptr;
    if (internalData && internalData[0] != '\0') {
        config.options.pipelineCachePath = std::string(internalData) + "/mgfx_pipeline_cache.bin";
    } else if (!paths.root.empty()) {
        config.options.pipelineCachePath = paths.root + "/mgfx_pipeline_cache.bin";
    } else if (!paths.sessionDir.empty()) {
        config.options.pipelineCachePath = paths.sessionDir + "/mgfx_pipeline_cache.bin";
    }
    config.hudFontPath = paths.hudFont;
    config.options.screenshotFrame = 0;
    config.options.resizeSmokeFrame = 0;
    config.options.noVsync = false;

    const mdojo::QuestLaunchPreferences launch = questLaunchPreferences(activity);
    if (launch.invalidRunSeconds)
        throw std::invalid_argument("invalid mdojoxr.runSeconds (use string 7|30|60)");
    if (launch.invalidCaptureAfterSeconds ||
        (launch.runSeconds == 7 && (launch.captureAfterSeconds != 5 || !launch.liveFrameTrace || launch.automatedTest)) ||
        (launch.captureAfterSeconds != 0 &&
         (!((launch.runSeconds == 7 && launch.captureAfterSeconds == 5) ||
            (launch.runSeconds == 30 && launch.captureAfterSeconds == 10)) ||
          !launch.liveFrameTrace || launch.automatedTest)))
        throw std::invalid_argument("timed capture requires live traced 7s/sec-5 or 30s/sec-10");
    config.options.questRunSeconds = launch.runSeconds;
    config.options.questCaptureAfterSeconds = launch.captureAfterSeconds;
    if (launch.invalidRoom01sDither)
        throw std::runtime_error("invalid mdojoxr.room01sDither (use on|off)");
    config.options.directDitherEnabled = launch.directDitherEnabled;
    if (launch.invalidXrFoveation)
        throw std::runtime_error("invalid mdojoxr.xrFoveation (use off|none|low|medium|high|dynamic)");
    config.options.questFoveation = launch.xrFoveation;
    config.options.questFoveationExplicit = launch.xrFoveationExplicit;
    if (launch.invalidXrRefreshHz)
        throw std::runtime_error("invalid mdojoxr.xrRefreshHz (use 0|72|80|90|120|auto)");
    config.options.questDisplayRefreshHz = launch.xrRefreshHz;
    config.options.xrRefreshAuto = launch.xrRefreshAuto;
    if (launch.invalidRoom)
        throw std::runtime_error("invalid mdojoxr.room");
    if (launch.invalidRoom03mRecipe)
        throw std::invalid_argument("invalid or conflicting mdojoxr.room03mRecipe");
    if (launch.invalidRoom05cRecipe)
        throw std::invalid_argument("invalid or conflicting mdojoxr.room05cRecipe");
    if (launch.room == mdojo::QuestRoom::Room03m) {
        const mdojo::QuestRoom03mLaunchIntent intent{
            .detail = launch.detail,
            .theme = launch.theme,
            .eyeResolution = launch.eyeResolution,
            .eyeScale = launch.eyeScale,
            .sceneScale = launch.sceneScale,
            .glowMode = launch.glowMode,
            .glowModeExplicit = launch.glowModeExplicit,
            .recipe = launch.room01sRecipe,
            .content = launch.room01sContent,
            .geometry = launch.room01sGeometry,
            .directDitherEnabled = launch.directDitherEnabled,
            .foveation = launch.xrFoveation,
            .automatedTest = launch.automatedTest,
            .profileWindows = launch.profileWindows,
            .invalidExtra = launch.invalidDetail || launch.invalidTheme ||
                launch.invalidEyeResolution || launch.invalidEyeScale || launch.invalidSceneScale ||
                launch.invalidGlowMode || launch.invalidRoom01sRecipe || launch.invalidRoom01sContent ||
                launch.invalidRoom01sGeometry || launch.invalidRoom01sDither || launch.invalidXrFoveation,
            .invalidProfileWindows = launch.invalidRoom03xProfileWindows,
        };
        if (!mdojo::admitsQuestRoom03mLaunch(intent))
            throw std::invalid_argument("Room03m rejects extras conflicting with its fixed Mobile High/Direct4/native-panel policy or bounded diagnostic windows");
    }
    switch (mdojo::checkQuestProc2AFixedSiblingLaunch(launch.room, {
        .detail = launch.detail,
        .invalidDetail = launch.invalidDetail,
        .theme = launch.theme,
        .invalidTheme = launch.invalidTheme,
        .eyeResolution = launch.eyeResolution,
        .invalidEyeResolution = launch.invalidEyeResolution,
        .eyeScale = launch.eyeScale,
        .invalidEyeScale = launch.invalidEyeScale,
        .sceneScale = launch.sceneScale,
        .invalidSceneScale = launch.invalidSceneScale,
        .glowMode = launch.glowMode,
        .invalidGlowMode = launch.invalidGlowMode,
        .glowModeExplicit = launch.glowModeExplicit,
        .recipe = launch.room01sRecipe,
        .invalidRoom01sRecipe = launch.invalidRoom01sRecipe,
        .content = launch.room01sContent,
        .invalidRoom01sContent = launch.invalidRoom01sContent,
        .geometry = launch.room01sGeometry,
        .invalidRoom01sGeometry = launch.invalidRoom01sGeometry,
        .directDitherEnabled = launch.directDitherEnabled,
        .foveation = launch.xrFoveation,
        .automatedTest = launch.automatedTest,
        .profileWindows = launch.profileWindows,
        .invalidProfileWindows = launch.invalidRoom03xProfileWindows,
    })) {
        case mdojo::QuestProc2AFixedSiblingRejection::None:
            break;
        case mdojo::QuestProc2AFixedSiblingRejection::EnvelopeConflict:
            throw std::invalid_argument(
                "Room03x/Room03x2/Room03s2/Room04x1/Room04a1 rejects extras conflicting with its fixed Mobile High/Direct4/native-panel policy");
        case mdojo::QuestProc2AFixedSiblingRejection::DiagnosticWindows:
            throw std::invalid_argument(
                "Room03x/Room03x2/Room03s2/Room04x1/Room04a1 diagnostic runs require 1, 2, or 5 profile windows");
    }

    mdojo::applyQuestRoomSelection(
        config.options, launch.room, paths.roomAsset, paths.room01sAsset);

    if (launch.invalidEyeResolution)
        throw std::runtime_error("Quest eye resolution must be recommended or panel");
    if (launch.invalidDiagnosticView)
        throw std::invalid_argument("diagnosticView must be legacy|front|rear|left|right|ceiling|floor|botany|emission");
    config.options.questDiagnosticView = launch.diagnosticView;
    config.options.questAutomatedTest = launch.automatedTest;
    const auto traceWindowLimit = mdojo::questFrameTraceWindowLimit(
        launch.room, launch.room05bFlow, launch.room05cFlow);
    if (launch.invalidFrameTrace ||
        (launch.frameTrace && (!launch.automatedTest || !traceWindowLimit ||
                               launch.profileWindows > *traceWindowLimit)))
        throw std::invalid_argument("frameTrace on|off requires a supported bounded automated room, including the selected Flow rooms");
    config.options.questFrameTrace = launch.frameTrace;
    if (launch.invalidLiveFrameTrace || (launch.liveFrameTrace &&
        (launch.automatedTest || launch.frameTrace || launch.invalidAutomationRunToken ||
         launch.diagnosticView != mdojo::QuestDiagnosticView::Legacy)))
        throw std::invalid_argument("liveFrameTrace requires live XR, a valid runToken and no diagnostic trace or view");
    config.options.questLiveFrameTrace = launch.liveFrameTrace;
    if (launch.captureAfterSeconds == 0) unsetenv("MGFX_XR_CAPTURE");
    if (launch.liveFrameTrace) {
        setenv("MGFX_FRAME_TIMING", "1", 1);
        config.options.questAutomationRunToken = launch.automationRunToken.data();
        config.options.sessionDir = mdojo::claimQuestAutomationOutputDirectory(
            paths.sessionDir, config.options.questAutomationRunToken).string();
        if (launch.captureAfterSeconds != 0) {
            setenv("MGFX_XR_CAPTURE", "1", 1);
            config.options.screenshotPath = config.options.sessionDir + "/left-eye.ppm";
        }
    }
    if (launch.automatedTest) {
        // Explicit synthetic benchmarks include CPU phase evidence. The flag
        // is process-local and leaves ordinary human play uninstrumented.
        setenv("MGFX_FRAME_TIMING", "1", 1);
        if (launch.invalidAutomationRunToken)
            throw std::runtime_error("Quest diagnostic launch token is missing or invalid");
        config.options.questAutomationRunToken = launch.automationRunToken.data();
        config.options.enableXR = false; // Graphics remains XR, canonical input is authored mock.
        config.options.questProfileWindows = launch.profileWindows;
        config.options.maxFrames = mdojo::questProfileSteps(launch.profileWindows);
        config.options.sessionDir = mdojo::claimQuestAutomationOutputDirectory(
            paths.sessionDir, config.options.questAutomationRunToken).string();
        config.options.screenshotFrame = config.options.maxFrames - 80; // After the final GPU window.
        config.options.screenshotPath = config.options.sessionDir + "/left-eye.ppm";
        config.options.mute = true;
        __android_log_print(ANDROID_LOG_INFO, kLogTag,
            "Quest automated-test basic: synthetic tracking/views, steps=%d, windows=%u",
            config.options.maxFrames, launch.profileWindows);
    }
    config.options.meleeGlowComfort = launch.glow;
    config.options.gfxProfile = launch.automatedTest ? mdojo::GfxProfileMode::Room01 : launch.gfxProfile;
    config.options.sceneTheme = launch.theme;
    if (launch.invalidRoom01sRecipe)
        throw std::runtime_error("invalid mdojoxr.room01sRender (use auto|composite-fxaa|direct2|direct4)");
    config.options.room01sRenderRecipe = launch.room01sRecipe;
    if (launch.invalidRoom01sContent)
        throw std::runtime_error("invalid mdojoxr.room01sContent (use reference|lean)");
    config.options.room01sContent = launch.room01sContent;
    if (launch.invalidRoom01sGeometry)
        throw std::runtime_error("invalid mdojoxr.room01sGeometry (use imported|shell-v1)");
    config.options.room01sGeometry = launch.room01sGeometry;
    config.options.questEyeResolution = launch.eyeResolution;
    config.options.questEyeRenderScale = launch.eyeScale;
    config.options.sceneRenderScale = launch.sceneScale;
    const auto variant = launch.room == mdojo::QuestRoom::Room01s1 ? "room01s1"
        : launch.room == mdojo::QuestRoom::Room01s2 ? "room01s2"
        : launch.room == mdojo::QuestRoom::Room01s3 ? "room01s3" : "";
    mdojo::applyRoom01sVariant(config.options, variant);
    const bool room02 = launch.room == mdojo::QuestRoom::Room02s1 || launch.room == mdojo::QuestRoom::Room02s2;
    mdojo::applyRoom02sVariant(config.options, launch.room == mdojo::QuestRoom::Room02s2
        ? "room02s2" : room02 ? "room02s1" : "");
    if (launch.room == mdojo::QuestRoom::Room04a1)
        mdojo::applyRoom04a1Selection(config.options, mdojo::kRoom04a1Uri);
    if (launch.room == mdojo::QuestRoom::Room04x1)
        mdojo::applyRoom04x1Selection(config.options, mdojo::kRoom04x1Uri);
    if (launch.room == mdojo::QuestRoom::Room03s2)
        mdojo::applyRoom03s2Selection(config.options, mdojo::kRoom03s2Uri);
    if (launch.room == mdojo::QuestRoom::Room03x2)
        mdojo::applyRoom03x2Selection(config.options, mdojo::kRoom03x2Uri);
    if (launch.room == mdojo::QuestRoom::Room03x)
        mdojo::applyRoom03xSelection(config.options, mdojo::kRoom03xUri);
    if (launch.room == mdojo::QuestRoom::Room03m)
        mdojo::applyRoom03mSelection(config.options, launch.room03mRecipe);
    if (launch.room05bFlow) {
        mdojo::applyRoom05bSelection(config.options, launch.room05bRecipe);
        if (config.options.room01sRenderRecipe == mdojo::Room01sRenderRecipe::Auto)
            config.options.room01sRenderRecipe = mdojo::Room01sRenderRecipe::Direct4;
    }
    if (launch.room05cFlow) {
        mdojo::applyRoom05cSelection(config.options, launch.room05cRecipe);
        if (config.options.room01sRenderRecipe == mdojo::Room01sRenderRecipe::Auto)
            config.options.room01sRenderRecipe = mdojo::Room01sRenderRecipe::Direct4;
    }
    if (launch.room == mdojo::QuestRoom::Room03a) {
        if (launch.invalidRoom03aVariant) throw std::invalid_argument("invalid fixed mdojoxr.room03aRecipe");
        mdojo::applyRoom03aSelection(config.options, std::string("procedural2a://room03a/") +
            std::string(mdojo::kRoom03aVariants.at(launch.room03aVariant)));
    }
    if (const auto* proc2b = mdojo::findQuestProc2BRoomRoute(launch.room)) {
        if (launch.invalidRoom03bRecipe) throw std::invalid_argument(proc2b->invalidRecipeError);
        const std::string_view selectedRecipe =
            launch.room03bRecipe[0] != '\0' ? std::string_view(launch.room03bRecipe.data())
                                            : proc2b->canonicalUri;
        proc2b->applySelection(config.options, selectedRecipe);
        if (config.options.room01sRenderRecipe == mdojo::Room01sRenderRecipe::Auto) {
            config.options.room01sRenderRecipe = mdojo::Room01sRenderRecipe::Direct4;
        }
    }
    const auto eyeResolution = mdojo::resolveQuestEyeResolution(
        config.options.questEyeResolution, mdojo::selectSceneAssets(config.options).roomAssetPath);
    if (eyeResolution == mdojo::QuestEyeResolution::Quest3Panel &&
        (launch.invalidEyeScale || launch.invalidSceneScale))
        throw std::runtime_error("Quest panel resolution rejects invalid eye/scene scale extras");
    const auto fixedEyeExtent = mdojo::resolveQuestFixedEyeExtent(
        eyeResolution, config.options.questEyeRenderScale, config.options.sceneRenderScale);
    config.options.questEyeResolution = eyeResolution;
    if (fixedEyeExtent) {
        __android_log_print(ANDROID_LOG_INFO, kLogTag,
            "Quest eye resolution requested: panel %ux%u per eye (unqualified candidate)",
            fixedEyeExtent->width, fixedEyeExtent->height);
    } else {
        __android_log_print(ANDROID_LOG_INFO, kLogTag,
            "Quest eye resolution requested: runtime recommendation with linear scale");
    }
    __android_log_print(ANDROID_LOG_INFO, kLogTag,
        "Quest scene scale requested: %.2f (output/HUD allocation independent)", config.options.sceneRenderScale);
    if (launch.invalidSceneScale) {
        __android_log_print(ANDROID_LOG_WARN, kLogTag,
            "Quest invalid scene-scale extra; using native (allowed: native, 0.75, 0.5)");
    }
    __android_log_print(ANDROID_LOG_INFO, kLogTag,
        "Quest eye scale requested: %.2f (linear axes, fixed startup allocation)", config.options.questEyeRenderScale);
    if (launch.invalidEyeScale) {
        __android_log_print(ANDROID_LOG_WARN, kLogTag,
            "Quest invalid eye-scale extra; using native (allowed: native, 0.75, 0.5)");
    }
    if (config.options.room01sGeometry == mdojo::Room01sGeometry::ShellV1 &&
        (eyeResolution != mdojo::QuestEyeResolution::Quest3Panel ||
         config.options.questEyeRenderScale != 1.0f || config.options.sceneRenderScale != 1.0f))
        throw std::runtime_error("Quest shell-v1 requires fixed panel resolution and unit eye/scene scales");
    config.graphics = mdojo::resolveGraphicsQuality(
        mdojo::GraphicsProfile::Mobile,
        mdojo::questPinsMobileHighDetail(launch.room, variant) ? mdojo::GraphicsDetail::High : launch.detail,
        launch.glowMode, config.options.room01sRenderRecipe);
    {
        const std::string_view glowName = mdojo::glowModeName(config.graphics.glow);
        __android_log_print(ANDROID_LOG_INFO, kLogTag,
            "Quest glow request: %.*s (effective rendering path is resolved by Engine)",
            static_cast<int>(glowName.size()), glowName.data());
    }
    if (launch.invalidGlowMode) {
        __android_log_print(ANDROID_LOG_WARN, kLogTag,
            "Quest invalid legacy glow-mode extra ignored (allowed: halo, bloom)");
    }
    if (launch.gfxProfile != mdojo::GfxProfileMode::Off) {
        __android_log_print(ANDROID_LOG_INFO, kLogTag,
                            "Quest gfx-profile enabled: room01 warmup=180 measure=900");
    } else if (launch.invalidProfile) {
        __android_log_print(ANDROID_LOG_WARN, kLogTag,
                            "Quest invalid gfx-profile extra; profiling remains off");
    }
    if (launch.invalidDetail) {
        __android_log_print(ANDROID_LOG_WARN, kLogTag,
                            "Quest invalid graphics-detail extra; using High");
    }
    if (launch.invalidTheme) {
        __android_log_print(ANDROID_LOG_WARN, kLogTag,
                            "Quest invalid scene-theme extra; using themes off");
    }
    if (launch.glow == mdojo::MeleeGlowComfort::Reduced) {
        __android_log_print(ANDROID_LOG_INFO, kLogTag,
                            "Quest reduced melee emission at startup (visual only)");
    } else if (launch.invalidGlow) {
        __android_log_print(ANDROID_LOG_WARN, kLogTag,
                            "Quest invalid melee glow extra; using normal emission");
    }
    const mdojo::QuestResearchLaunch research = launch.research;
    if (research == mdojo::QuestResearchLaunch::Melee ||
        research == mdojo::QuestResearchLaunch::Mixed) {
        const std::string_view token = research == mdojo::QuestResearchLaunch::Melee
            ? "melee" : "mixed";
        (void)mdojo::selectBasicResearchExercise(config.options, token);
        __android_log_print(ANDROID_LOG_INFO, kLogTag,
                            "Quest explicit research exercise: %.*s (arcade model)",
                            static_cast<int>(token.size()), token.data());
    } else if (research == mdojo::QuestResearchLaunch::Invalid) {
        __android_log_print(ANDROID_LOG_WARN, kLogTag,
                            "Quest invalid research launch extra; using default Deflection");
    }
    mdojo::validateProceduralRoomSelections(config.options);
    return config;
}

}  // namespace

extern "C" void android_main(android_app* app) {
    // Required by native_app_glue when linked from a shared NativeActivity
    // library; keeps the glue entry symbols from being stripped.
    app_dummy();
    if (app == nullptr || app->activity == nullptr) {
        logError("Android NativeActivity state is unavailable");
        return;
    }

    // Keep the lifecycle callback owner alive through finish/PAUSE/STOP/DESTROY,
    // including startup failures. NativeActivity's UI thread waits for these
    // commands to be acknowledged by native_app_glue.
    mdojo::android::QuestAndroidHost host(*app);
    try {
        const mdojo::android::QuestRuntimePaths paths =
            mdojo::android::prepareQuestRuntimeAssets(*app);
        mdojo::QuestApp quest(makeQuestConfig(paths, app->activity));

        const mdojo::QuestRunReport report = quest.run(
            host,
            static_cast<void*>(app->activity->vm),
            static_cast<void*>(app->activity->clazz));
        logRunReport(report);
    } catch (const std::exception& error) {
        mdojo::QuestRunReport report;
        report.failOperation(mdojo::OperationalFailureStage::AndroidStartup,
                             error.what());
        logRunReport(report);
    } catch (...) {
        mdojo::QuestRunReport report;
        report.failOperation(mdojo::OperationalFailureStage::AndroidStartup,
                             "unknown non-standard exception");
        logRunReport(report);
    }
    if (app->destroyRequested == 0) ANativeActivity_finish(app->activity);
    // Returning immediately after finish strands pending pause/stop callbacks
    // and can leave an ANR dialog blocking the next unattended launch.
    while (app->destroyRequested == 0) host.pollEvents(50);
}

#endif  // __ANDROID__
