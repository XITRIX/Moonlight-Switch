#pragma once
#ifdef __SWITCH2__

#include <atomic>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include "FramePacer.hpp"
#include "IFFmpegVideoDecoder.hpp"
#include "Switch2NativeFrame.hpp"
extern "C"
{
#include <switch2/video/decoder.h>
}

class FFmpegVideoDecoder;

class Switch2VideoDecoder : public IFFmpegVideoDecoder
{
  public:
    ~Switch2VideoDecoder() override;
    int setup(int format, int width, int height, int fps, void*, int) override;
    void start() override;
    void stop() override;
    void cleanup() override;
    int submit_decode_unit(PDECODE_UNIT unit) override;
    int capabilities() const override;
    VideoDecodeStats* video_decode_stats() override;

    // VIDEO_FORMAT_* bits the SDK decodes in hardware, and the ones this
    // build's FFmpeg has a software decoder for.
    static int hardwareFormats();
    static int softwareFormats();
    // Whether Smooth motion paces the running stream.
    static bool smoothMotion();

  private:
    bool openHardware(const std::vector<uint8_t>& config);
    void closeHardware(); // Call with m_mutex held, after stopping the reader on cleanup.
    bool drain(uint64_t timeout); // All SDK access is serialized by m_mutex.
    void readFrames();
    void releasePaced();
    void fail(const char* operation, Result rc);
    int dropOversized(int bytes);
    int requestIdr();

    std::shared_ptr<Switch2DecoderPool> m_pool;
    bool m_open        = false;
    bool m_need_idr    = true;
    bool m_first_frame = false;
    int m_format = 0, m_width = 0, m_height = 0, m_fps = 0;
    uint32_t m_last_frame  = 0;
    bool m_have_last_frame = false;
    uint64_t m_started_ms = 0, m_window_ms = 0;
    uint64_t m_retry_after_ms = 0;
    uint64_t m_idr_requested_ms = 0;
    unsigned m_oversized = 0;
    bool m_skip_to_idr   = false;
    std::unique_ptr<FFmpegVideoDecoder> m_software;
    std::atomic<bool> m_stopped { true };
    std::thread m_reader;
    std::mutex m_mutex;
    VideoDecodeStats m_progress { }, m_snapshot { };
    struct PendingTime
    {
        int64_t stamp;
        uint64_t submittedUs;
        bool repeat; // The host's repeat of the last frame.
    };
    struct PacedFrame
    {
        AVFrame* frame   = nullptr;
        int64_t pts      = 0;
        bool repeat      = false;
        uint64_t readyNs = 0;
    };
    std::deque<PendingTime> m_pending_times;
    bool m_processing_seen = false;
    bool m_pace            = false;
    FramePacer m_pacer;
    std::deque<PacedFrame> m_paced; // Decoded, waiting for the reader to release them.
    uint64_t m_sleeps = 0, m_oversleep_sum_ns = 0, m_oversleep_max_ns = 0;
    uint64_t m_last_output_us = 0;
};
#endif
