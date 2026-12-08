#pragma once

#include <cstdint>

// The display shows one frame per refresh. A stream above its refresh rate
// only has the host encode frames that the console then drops.
namespace DisplayRefresh
{
// How long a display asked for a higher refresh rate gets to switch to it.
constexpr uint64_t settleMs = 1000;

// The frame rate to ask the host for. A refresh rate of 0 is unknown.
inline int streamFps(int fps, int refreshHz)
{
    return refreshHz > 0 && fps > refreshHz ? refreshHz : fps;
}

// Whether to hold the request back: the display was asked for askedHz and
// still runs slower than both it and the stream.
inline bool settling(int fps, int refreshHz, int askedHz, uint64_t elapsedMs)
{
    return refreshHz > 0 && refreshHz < fps && refreshHz < askedHz && elapsedMs < settleMs;
}
} // namespace DisplayRefresh
