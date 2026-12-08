#include "MoonlightSession.hpp"
#include "AVFrameHolder.hpp"
#include "DisplayRefresh.hpp"
#include "GameStreamClient.hpp"
#include "InputManager.hpp"
#include "Settings.hpp"
#include "borealis.hpp"
#include <atomic>
#include <string.h>
#ifdef __SWITCH2__
#include "video/Vulkan/Switch2VulkanContext.hpp"
#include "Switch2Display.hpp"
#include "Switch2VideoDecoder.hpp"
#include <switch.h>
#endif

#if defined(PLATFORM_IOS) || defined(PLATFORM_VISIONOS)
extern void getWindowSize(int* w, int* h);
#endif

using namespace brls;

int m_video_format;
static MoonlightSession* m_active_session = nullptr;
static std::atomic<uint64_t> m_session_generation{0};
static MoonlightSessionDecoderAndRenderProvider* m_provider = nullptr;


MoonlightSession* MoonlightSession::activeSession() {
    return m_active_session;
}

void MoonlightSession::requestRestart() {
    // Read only the token on the decoder thread. The session itself belongs
    // to the main thread and may be gone by the time this task is processed.
    const uint64_t generation = m_session_generation.load();
    brls::sync([generation] {
        if (m_active_session && m_active_session->m_generation == generation)
            m_active_session->restart();
    });
}

void MoonlightSession::set_provider(
    MoonlightSessionDecoderAndRenderProvider* provider) {
    m_provider = provider;
}

MoonlightSession::MoonlightSession(const std::string& address, int app_id) {
    m_address = address;
    m_app_id = app_id;
    m_active_session = this;
    m_generation = ++m_session_generation;

    m_video_decoder = m_provider->video_decoder();
    m_video_renderer = m_provider->video_renderer();
    m_audio_renderer = m_provider->audio_renderer();
}

MoonlightSession::~MoonlightSession() {
    if (m_video_decoder) {
        delete m_video_decoder;
    }

    if (m_video_renderer) {
        delete m_video_renderer;
    }

    if (m_audio_renderer) {
        delete m_audio_renderer;
    }

#ifdef __SWITCH2__
    if (auto* context = Switch2VulkanContext::current())
        context->setDockedHighRefresh(false);
#endif
    m_active_session = nullptr;
}

// MARK: Connection callbacks

static const char* stages[] = {"STAGE_NONE",
                               "STAGE_PLATFORM_INIT",
                               "STAGE_NAME_RESOLUTION",
                               "STAGE_RTSP_HANDSHAKE",
                               "STAGE_CONTROL_STREAM_INIT",
                               "STAGE_VIDEO_STREAM_INIT",
                               "STAGE_AUDIO_STREAM_INIT",
                               "STAGE_INPUT_STREAM_INIT",
                               "STAGE_CONTROL_STREAM_START",
                               "STAGE_VIDEO_STREAM_START",
                               "STAGE_AUDIO_STREAM_START",
                               "STAGE_INPUT_STREAM_START"};

void MoonlightSession::connection_stage_starting(int stage) {
    brls::Logger::info("MoonlightSession: Starting: {}", stages[stage]);
}

void MoonlightSession::connection_stage_complete(int stage) {
    brls::Logger::info("MoonlightSession: Complete: {}", stages[stage]);
}

void MoonlightSession::connection_stage_failed(int stage, int error_code) {
    brls::Logger::error("MoonlightSession: Failed: {} with error code: {}", stages[stage], error_code);
}

void MoonlightSession::connection_started() {
    brls::Logger::info("MoonlightSession: Connection started");
    if (!m_active_session)
        return;

    MoonlightInputManager::instance().resetControllerState();
    m_active_session->m_stop_requested = false;
    m_active_session->m_is_active = true;
}

void MoonlightSession::connection_terminated(int error_code) {
    brls::Logger::info("MoonlightSession: Connection terminated with code: {}", error_code);

    // This runs on moonlight-common-c's termination thread. libnx cannot
    // detach threads, so on Switch the library joins this thread instead
    // (#328), and calling LiStopConnection() from here would deadlock waiting
    // for the thread that is waiting for us. Hand the work to the main thread.
    const uint64_t generation = m_session_generation.load();
    brls::sync([generation, error_code] {
        if (m_active_session && m_active_session->m_generation == generation)
            m_active_session->handle_connection_terminated(error_code);
    });
}

void MoonlightSession::handle_connection_terminated(int error_code) {
    if (m_stop_requested) {
        brls::Logger::info("MoonlightSession: Termination acknowledged after stop request");
        m_is_active = false;
        m_is_terminated = true;
        return;
    }

    // No video packet ever arrived, so a reconnect would only wait again.
    // Usually the PC's firewall is dropping the video port.
    if (error_code == ML_ERROR_NO_VIDEO_TRAFFIC) {
        brls::Logger::info("MoonlightSession: No video traffic from the host");
        m_termination_error = error_code;
        m_is_active = false;
        m_is_terminated = true;
        return;
    }

    if (error_code != 0) {
        brls::Logger::info("MoonlightSession: Reconnection attempt");
        restart();
        return;
    }

    m_is_active = false;
    m_is_terminated = true;
}

void MoonlightSession::connection_log_message(const char* format, ...) {
    va_list arglist;
    va_start(arglist, format);
    va_list copy;
    va_copy(copy, arglist);
    const int size = vsnprintf(NULL, 0, format, copy);
    va_end(copy);

    std::string message(size > 0 ? size : 0, ' ');
    if (size > 0)
        vsnprintf(message.data(), message.size() + 1, format, arglist);
    va_end(arglist);

    while (!message.empty() && (message.back() == '\n' || message.back() == '\r'))
        message.pop_back();

    // Pass the text as an argument: library messages may contain { or }.
    brls::Logger::info("{}", message);
}

void MoonlightSession::connection_rumble(unsigned short controller,
                                         unsigned short lowFreqMotor,
                                         unsigned short highFreqMotor) {
    MoonlightInputManager::instance().handleRumble(controller, lowFreqMotor,
                                                   highFreqMotor);
}


void MoonlightSession::connection_rumble_triggers(uint16_t controllerNumber, 
                                                  uint16_t leftTriggerMotor, 
                                                  uint16_t rightTriggerMotor) 
{
    MoonlightInputManager::instance().handleRumbleTriggers(controllerNumber, leftTriggerMotor, rightTriggerMotor);
}

void MoonlightSession::connection_status_update(int connection_status) {
    if (m_active_session) {
        m_active_session->m_connection_status_is_poor =
            connection_status == CONN_STATUS_POOR;
    }
}

void MoonlightSession::connection_set_hdr_mode(bool use_hdr) {
    if (m_active_session) {
        m_active_session->m_use_hdr = use_hdr;
    }
}

// MARK: Video decoder callbacks

int MoonlightSession::video_decoder_setup(int video_format, int width,
                                          int height, int redraw_rate,
                                          void* context, int dr_flags) {
    m_video_format = video_format;
    if (m_active_session) {
        m_active_session->m_stream_format = video_format;
        m_active_session->m_stream_height = height;
        m_active_session->m_stream_fps = redraw_rate;
    }
    if (m_active_session && m_active_session->m_video_decoder) {
        return m_active_session->m_video_decoder->setup(
            video_format, width, height, redraw_rate, context, dr_flags);
    }
    return DR_OK;
}

void MoonlightSession::video_decoder_start() {
    if (m_active_session && m_active_session->m_video_decoder) {
        m_active_session->m_video_decoder->start();
    }
}

void MoonlightSession::video_decoder_stop() {
    if (m_active_session && m_active_session->m_video_decoder) {
        m_active_session->m_video_decoder->stop();
    }
}

void MoonlightSession::video_decoder_cleanup() {
    if (m_active_session && m_active_session->m_video_decoder) {
        m_active_session->m_video_decoder->cleanup();
    }
}

int MoonlightSession::video_decoder_submit_decode_unit(
    PDECODE_UNIT decode_unit) {
    const uint64_t now = LiGetMicroseconds();
    const auto age = std::chrono::microseconds(
        now > decode_unit->receiveTimeUs ? now - decode_unit->receiveTimeUs : 0);
    AVFrameHolder::instance().recordArrival(
        int64_t(decode_unit->presentationTimeUs) * 1000,
        std::chrono::steady_clock::now() - age);

    if (m_active_session && m_active_session->m_video_decoder) {
        return m_active_session->m_video_decoder->submit_decode_unit(
            decode_unit);
    }
    return DR_OK;
}

// MARK: Audio callbacks

int MoonlightSession::audio_renderer_init(
    int audio_configuration, const POPUS_MULTISTREAM_CONFIGURATION opus_config,
    void* context, int ar_flags) {
    if (m_active_session && m_active_session->m_audio_renderer) {
        return m_active_session->m_audio_renderer->init(
            audio_configuration, opus_config, context, ar_flags);
    }
    return DR_OK;
}

void MoonlightSession::audio_renderer_start() {
    if (m_active_session && m_active_session->m_audio_renderer) {
        m_active_session->m_audio_renderer->start();
    }
}

void MoonlightSession::audio_renderer_stop() {
    if (m_active_session && m_active_session->m_audio_renderer) {
        m_active_session->m_audio_renderer->stop();
    }
}

void MoonlightSession::audio_renderer_cleanup() {
    if (m_active_session && m_active_session->m_audio_renderer) {
        m_active_session->m_audio_renderer->cleanup();
    }
}

void MoonlightSession::audio_renderer_decode_and_play_sample(
    char* sample_data, int sample_length) {
    if (m_active_session && m_active_session->m_audio_renderer) {
        m_active_session->m_audio_renderer->decode_and_play_sample(
            sample_data, sample_length);
    }
}

// MARK: MoonlightSession

#ifdef __SWITCH__
// Switch 1 always outputs 60 Hz.
static int display_refresh_rate() {
#ifdef __SWITCH2__
    return switch2RefreshRate();
#else
    return 60;
#endif
}

#ifdef __SWITCH2__
// No TV mode gives 120 Hz above 1440p, and a 60 fps stream doesn't need it.
static bool wants_high_refresh(const STREAM_CONFIGURATION& config) {
    return config.fps >= 120 && config.height <= 1440;
}
#endif

// The refresh rate the app asks the display for. Handheld, borealis always
// asks for 120 Hz; docked, only for the streams in wants_high_refresh().
static int asked_refresh_rate(const STREAM_CONFIGURATION& config) {
#ifdef __SWITCH2__
    if (appletGetOperationMode() == AppletOperationMode_Handheld ||
        wants_high_refresh(config))
        return 120;
#else
    (void)config;
#endif
    return 60;
}
#endif

static void stream_size(int& w, int& h) {
    int resolution = Settings::instance().resolution();
    h = resolution;
    w = h * 16 / 9;
    if (resolution == -1) {
#ifdef __SWITCH2__
        u32 nativeWidth = Application::windowWidth, nativeHeight = Application::windowHeight;
        nwindowGetDimensions(nwindowGetDefault(), &nativeWidth, &nativeHeight);
        w = nativeWidth;
        h = nativeHeight;
#elif defined(PLATFORM_IOS) || defined(PLATFORM_VISIONOS)
        getWindowSize(&w, &h);
#else
        h = Application::windowHeight;
        w = Application::windowWidth;
#endif

        int nativeResolutionScale = Settings::instance().native_resolution_scale();
        if (nativeResolutionScale != 100 && w > 0 && h > 0) {
            w = (w * nativeResolutionScale + 50) / 100;
            h = (h * nativeResolutionScale + 50) / 100;
        }
    }

    // Prohibit odd values rounding up
    if ((h & 1) == 1) {
        h += 1;
    }

    if ((w & 1) == 1) {
        w += 1;
    }
}

void MoonlightSession::start(ServerCallback<bool> callback, bool is_sunshine) {
    m_is_sunshine = is_sunshine;
    m_stop_requested = false;
    m_is_terminated = false;
    m_termination_error = 0;
    m_display_size_changed_ms = 0;

    LiInitializeStreamConfiguration(&m_config);

    stream_size(m_config.width, m_config.height);
    m_config.fps = Settings::instance().fps();
#ifdef __SWITCH2__
    if (auto* context = Switch2VulkanContext::current())
        context->setDockedHighRefresh(wants_high_refresh(m_config));
    m_config.colorSpace = COLORSPACE_REC_709;
    m_config.colorRange = COLOR_RANGE_LIMITED;
#endif
    m_config.audioConfiguration = AUDIO_CONFIGURATION_STEREO;
    m_config.packetSize = 1392;
    m_config.streamingRemotely = STREAM_CFG_AUTO;
    m_config.bitrate = Settings::instance().bitrate();
    m_config.encryptionFlags = m_is_sunshine ? ENCFLG_ALL : ENCFLG_VIDEO;

    switch (Settings::instance().video_codec()) {
    case H264:
        m_config.supportedVideoFormats = VIDEO_FORMAT_H264;
        break;
    case H265:
        m_config.supportedVideoFormats = VIDEO_FORMAT_H265;
            if (Settings::instance().request_hdr())
                m_config.supportedVideoFormats |= VIDEO_FORMAT_H265_MAIN10;
        break;
    case AV1:
        m_config.supportedVideoFormats = VIDEO_FORMAT_AV1_MAIN8;
            if (Settings::instance().request_hdr())
                m_config.supportedVideoFormats |= VIDEO_FORMAT_AV1_MAIN10;
        break;
    default:
        break;
    }

#ifdef __SWITCH2__
    m_config.supportedVideoFormats &=
        Switch2VideoDecoder::hardwareFormats() | Switch2VideoDecoder::softwareFormats();
    if (!m_config.supportedVideoFormats) {
        brls::Logger::warning("No decoder for the selected codec, using H.264");
        m_config.supportedVideoFormats = VIDEO_FORMAT_H264;
    }
#endif

    LiInitializeConnectionCallbacks(&m_connection_callbacks);
    m_connection_callbacks.stageStarting = connection_stage_starting;
    m_connection_callbacks.stageComplete = connection_stage_complete;
    m_connection_callbacks.stageFailed = connection_stage_failed;
    m_connection_callbacks.connectionStarted = connection_started;
    m_connection_callbacks.connectionTerminated = connection_terminated;
    m_connection_callbacks.logMessage = connection_log_message;
    m_connection_callbacks.rumble = connection_rumble;
    m_connection_callbacks.rumbleTriggers = connection_rumble_triggers;
    m_connection_callbacks.connectionStatusUpdate = connection_status_update;
    m_connection_callbacks.setHdrMode = connection_set_hdr_mode;

    LiInitializeVideoCallbacks(&m_video_callbacks);
    m_video_callbacks.setup = video_decoder_setup;
    m_video_callbacks.start = video_decoder_start;
    m_video_callbacks.stop = video_decoder_stop;
    m_video_callbacks.cleanup = video_decoder_cleanup;
    m_video_callbacks.submitDecodeUnit = video_decoder_submit_decode_unit;

    if (m_video_decoder) {
        m_video_callbacks.capabilities = m_video_decoder->capabilities();
    }

    LiInitializeAudioCallbacks(&m_audio_callbacks);
    m_audio_callbacks.init = audio_renderer_init;
    m_audio_callbacks.start = audio_renderer_start;
    m_audio_callbacks.stop = audio_renderer_stop;
    m_audio_callbacks.cleanup = audio_renderer_cleanup;
    m_audio_callbacks.decodeAndPlaySample =
        audio_renderer_decode_and_play_sample;

    if (m_audio_renderer) {
        m_audio_callbacks.capabilities = m_audio_renderer->capabilities();
    }

#ifdef __SWITCH__
    launch_at_display_rate(callback, m_config.fps, LiGetMillis());
#else
    launch(callback);
#endif
}

#ifdef __SWITCH__
// Frames above the refresh rate are dropped on the console, so ask for no
// more. A display that was just asked for 120 Hz gets a moment to switch.
void MoonlightSession::launch_at_display_rate(ServerCallback<bool> callback,
                                              int fps, uint64_t since_ms) {
    const int refresh = display_refresh_rate();
    if (DisplayRefresh::settling(fps, refresh, asked_refresh_rate(m_config),
                                 LiGetMillis() - since_ms)) {
        brls::delay(20, [generation = m_generation, callback, fps, since_ms] {
            if (m_active_session && m_active_session->m_generation == generation &&
                !m_active_session->m_stop_requested)
                m_active_session->launch_at_display_rate(callback, fps, since_ms);
        });
        return;
    }

    m_config.fps = DisplayRefresh::streamFps(fps, refresh);
    brls::Logger::info("MoonlightSession: requesting {} fps for {} fps setting, display at {} Hz",
                       m_config.fps, fps, refresh);
    launch(callback);
}
#endif

void MoonlightSession::launch(ServerCallback<bool> callback) {
    GameStreamClient::instance().start(
        m_address, m_config, m_app_id, [this, callback](auto result) {
            if (result.isSuccess()) {
                m_config = result.value();
                brls::async([this, callback]() mutable {
                    auto m_data =
                        GameStreamClient::instance().server_data(m_address);

                    int result = LiStartConnection(
                        &m_data.serverInfo, &m_config, &m_connection_callbacks,
                        &m_video_callbacks, &m_audio_callbacks, NULL, 0, NULL, 0);

                    if (result != 0) {
                        LiStopConnection();
                        callback(
                            GSResult<bool>::failure("error/stream_start"_i18n));
                    } else {
                        callback(GSResult<bool>::success(true));
                    }
                });
            } else {
                brls::Logger::error(
                    "MoonlightSession: Failed to start stream: {}",
                    result.error().c_str());
                callback(GSResult<bool>::failure(result.error()));
            }
        });
}

void MoonlightSession::stop(int terminate_app) {
    if (m_stop_requested.exchange(true))
        return;

    m_is_active = false;

    if (terminate_app) {
        GameStreamClient::instance().quit(m_address, [](auto _) {});
    }

    if (!m_suspended && m_video_renderer)
        m_video_renderer->invalidateHardwareResources();
    LiStopConnection();
}

void MoonlightSession::restart() {
    // Queued from the decoder thread with brls::sync; the user may have
    // stopped the stream before it ran. Don't bring it back.
    if (m_stop_requested || m_is_terminated)
        return;

    // Borealis can keep processing queued tasks while the console sleeps.
    // Leave decoder/GPU teardown until the render thread is back in focus.
    if (m_suspended) {
        m_restart_pending = true;
        return;
    }

    m_restart_pending = false;
    m_is_active = false;
    if (m_video_renderer)
        m_video_renderer->invalidateHardwareResources();
    m_invalidate_renderer_pending = false;
    LiStopConnection();
    m_generation = ++m_session_generation;

    start([generation = m_generation](const GSResult<bool>& result) {
        brls::sync([generation, result] {
            if (!m_active_session || m_active_session->m_generation != generation)
                return;
            if (result.isSuccess()) {
                brls::Logger::info("MoonlightSession: Reconnected");
            } else {
                brls::Logger::info("MoonlightSession: Reconnection failed");
                m_active_session->m_is_active = false;
                m_active_session->m_is_terminated = true;
            }
        });
    }, m_is_sunshine);
}

void MoonlightSession::follow_display_size() {
    // With the Native resolution the stream follows the display, so docking
    // or undocking reconnects at the new size once it has settled.
    if (Settings::instance().resolution() != -1)
        return;

    int width, height;
    stream_size(width, height);
    if (width == m_config.width && height == m_config.height) {
        m_display_size_changed_ms = 0;
        return;
    }

    const uint64_t now = LiGetMillis();
    if (m_display_size_changed_ms == 0)
        m_display_size_changed_ms = now;
    if (now - m_display_size_changed_ms < 1000)
        return;

    brls::Logger::info("MoonlightSession: display changed from {}x{} to {}x{}, reconnecting",
                       m_config.width, m_config.height, width, height);
    restart();
}

void MoonlightSession::set_suspended(bool suspended) {
    if (m_suspended == suspended)
        return;

    m_suspended = suspended;
    brls::Logger::info("MoonlightSession: rendering {}",
                       suspended ? "suspended" : "resumed");

    // The renderer belongs to the decoder callbacks, so let draw() reset it
    // on the render thread instead of reaching for it from here.
    if (!suspended)
        m_invalidate_renderer_pending = true;
}

void MoonlightSession::draw(NVGcontext* vg, int width, int height) {
    // Off screen nothing we draw is shown, and during a sleep the graphics
    // service may be going away underneath us.
    if (m_suspended)
        return;

    if (m_restart_pending)
        restart();

    if (!m_is_active)
        return;

#ifdef PLATFORM_SWITCH
    follow_display_size();
#endif

    if (m_video_decoder && m_video_renderer) {
        if (m_invalidate_renderer_pending) {
            m_invalidate_renderer_pending = false;
            m_video_renderer->invalidateHardwareResources();
        }

        bool consumed = false;
        AVFrameHolder::instance().get(
            [this, vg, width, height](AVFrame* frame) {
                m_video_renderer->draw(vg, width, height, frame, m_video_format);
            }, &consumed);
#ifdef __SWITCH2__
        if (auto* context = Switch2VulkanContext::current())
            context->videoFrameChanged(consumed);
#endif

        const uint64_t now = LiGetMillis();
        if (m_last_stats_update_ms == 0 || now - m_last_stats_update_ms >= 250) {
            m_session_stats.video_decode_stats =
                *m_video_decoder->video_decode_stats();
            m_session_stats.video_render_stats =
                *m_video_renderer->video_render_stats();
            m_last_stats_update_ms = now;
        }
    }
}
