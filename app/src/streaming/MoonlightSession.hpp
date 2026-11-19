#pragma once

#include "GameStreamClient.hpp"
#include "MoonlightSessionDecoderAndRenderProvider.hpp"
#include <atomic>
#include <nanovg.h>

struct SessionStats {
    VideoDecodeStats video_decode_stats;
    VideoRenderStats video_render_stats;
};

class MoonlightSession {
  public:
    static void
    set_provider(MoonlightSessionDecoderAndRenderProvider* provider);

    MoonlightSession(const std::string& address, int app_id);
    ~MoonlightSession();

    static MoonlightSession* activeSession();
    static void requestRestart();

    // The stream size the current settings ask for, with Native resolved.
    static void stream_resolution(int* width, int* height);

    void start(ServerCallback<bool> callback, bool is_sunshine);
    void stop(int terminate_app);
    void set_address(const std::string& address) { m_address = address; }

    void restart();

    // Applies to the Automatic bitrate from the next connection on.
    void set_bitrate_scale(float scale) { m_bitrate_scale = scale; }

    void draw(NVGcontext* vg, int width, int height);

    // Stop touching the GPU while the app is off screen, and drop renderer
    // state that may not survive a console sleep once it is back.
    void set_suspended(bool suspended);
    bool is_suspended() const { return m_suspended; }

    bool is_active() const { return m_is_active; }
    bool is_terminated() const { return m_is_terminated; }
    // The connection was cut and is being brought back.
    bool is_reconnecting() const { return m_outage_since_ms != 0; }
    int termination_error() const { return m_termination_error; }
    // Why the stream ended, or empty when the host or the user ended it.
    std::string termination_message() const;

    bool connection_status_is_poor() const {
        return m_connection_status_is_poor;
    }

    bool use_hdr() const {
        return m_use_hdr;
    }

    const STREAM_CONFIGURATION& requested_config() const { return m_config; }
    int stream_format() const { return m_stream_format; }
    int stream_height() const { return m_stream_height; }
    int stream_fps() const { return m_stream_fps; }

    SessionStats* session_stats() const {
        return (SessionStats*)&m_session_stats;
    }

  private:
    static void connection_stage_starting(int);
    static void connection_stage_complete(int);
    static void connection_stage_failed(int, int);
    static void connection_started();
    static void connection_terminated(int);
    void handle_connection_terminated(int error_code);
    void retry_later(const std::string& error);
    void resume_if_running(const GSResult<SERVER_DATA>& result);
    void reconnect();
    void give_up(const std::string& error);
    void follow_display_size();
    static void connection_log_message(const char* format, ...);
    static void connection_rumble(unsigned short, unsigned short,
                                  unsigned short);
    static void connection_rumble_triggers(uint16_t controllerNumber,
                                           uint16_t leftTriggerMotor, uint16_t rightTriggerMotor);
    static void connection_status_update(int);
    static void connection_set_hdr_mode(bool);

    static int video_decoder_setup(int, int, int, int, void*, int);
    static void video_decoder_start();
    static void video_decoder_stop();
    static void video_decoder_cleanup();
    static int video_decoder_submit_decode_unit(PDECODE_UNIT);

    static int audio_renderer_init(int, const POPUS_MULTISTREAM_CONFIGURATION,
                                   void*, int);
    static void audio_renderer_start();
    static void audio_renderer_stop();
    static void audio_renderer_cleanup();
    static void audio_renderer_decode_and_play_sample(char*, int);

    std::string m_address;
    int m_app_id;
    bool m_is_sunshine = false;
    STREAM_CONFIGURATION m_config;
    CONNECTION_LISTENER_CALLBACKS m_connection_callbacks;
    DECODER_RENDERER_CALLBACKS m_video_callbacks;
    AUDIO_RENDERER_CALLBACKS m_audio_callbacks;

    IFFmpegVideoDecoder* m_video_decoder = nullptr;
    IVideoRenderer* m_video_renderer = nullptr;
    IAudioRenderer* m_audio_renderer = nullptr;

    std::atomic<bool> m_is_active{false};
    std::atomic<bool> m_is_terminated{false};
    std::atomic<bool> m_stop_requested{false};
    uint64_t m_generation = 0;
    int m_termination_error = 0;
    std::atomic<int> m_failed_stage{0};
    bool m_reconnect_failed = false;
    std::string m_reconnect_error;
    uint64_t m_outage_since_ms = 0;
    uint64_t m_retry_at_ms = 0;
    size_t m_reconnect_attempt = 0;
    uint64_t m_last_cut_ms = 0;
    int m_cuts = 0;
    bool m_connection_status_is_poor = false;
    float m_bitrate_scale = 1.0f;
    bool m_suspended = false;
    bool m_invalidate_renderer_pending = false;
    bool m_restart_pending = false;
    bool m_use_hdr = false;
    int m_stream_format = 0;
    int m_stream_height = 0;
    int m_stream_fps = 0;

    SessionStats m_session_stats = {};
    uint64_t m_last_stats_update_ms = 0;
    uint64_t m_display_size_changed_ms = 0;
};
