#pragma once

#include "Singleton.hpp"
#include <borealis.hpp>
#include <map>
#include <cctype>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>
#ifdef __SWITCH__
#include <borealis/platforms/switch/half_joycon_mapping.hpp>
#endif

enum VideoCodec : int { H264, H265, AV1 };
std::string getVideoCodecName(VideoCodec codec);

enum UpscalingMode : int { UPSCALING_OFF, UPSCALING_METALFX, UPSCALING_FSR1 };

enum AudioBackend : int {
    SDL,
#ifdef __SWITCH__
    AUDREN,
#endif
};

enum KeyboardType : int { COMPACT, FULLSIZED };

enum class ButtonOverrideType : int { NONE, SCREENSHOT, HOME, CHAT };

enum class StreamStatsMode : int { OFF, COMPACT, DETAILED };

enum class PowerProfile : int { AUTO, BATTERY_SAVER, PERFORMANCE };

struct KeyMappingLayout {
    std::string title;
    bool editable;
    std::map<int, int> mapping;
};

struct KeyComboOptions {
    int holdTime;
    std::vector<brls::ControllerButton> buttons;
};

struct App {
    std::string name;
    int app_id;
};

struct Host {
    std::string address;
    std::string remoteAddress;
    std::string hostname;
    std::string mac;
    std::string serverCert;
    std::vector<App> favorites;

    [[nodiscard]] std::vector<std::string> connection_addresses() const {
        std::vector<std::string> addresses;
        if (!address.empty())
            addresses.push_back(address);
        if (!remoteAddress.empty() && remoteAddress != address)
            addresses.push_back(remoteAddress);
        return addresses;
    }

    [[nodiscard]] std::string preferred_address() const {
        return !address.empty() ? address : remoteAddress;
    }

    [[nodiscard]] bool has_address(const std::string& value) const {
        return !value.empty() &&
               (address == value || remoteAddress == value);
    }
};

/**
 * The twelve hex digits of a MAC address, or an empty string if it is not one.
 *
 * Accepts what normalize_mac_address() accepts for Wake-on-LAN: colon, dash or
 * space separators, or none.
 */
inline std::string mac_hex_digits(const std::string& mac) {
    std::string digits;
    for (unsigned char ch : mac) {
        if (ch == ':' || ch == '-' || std::isspace(ch))
            continue;
        if (!std::isxdigit(ch))
            return "";
        digits.push_back(static_cast<char>(ch));
    }

    return digits.size() == 12 ? digits : "";
}

/**
 * Whether a MAC address is the all zero placeholder.
 *
 * Sunshine answers every HTTP serverinfo with it, so that is what an unpaired
 * client sees, and uses it over HTTPS when it cannot find the real MAC.
 */
inline bool is_placeholder_mac(const std::string& mac) {
    const std::string digits = mac_hex_digits(mac);
    return !digits.empty() &&
           digits.find_first_not_of('0') == std::string::npos;
}

/**
 * Whether a MAC address identifies a host.
 *
 * A host is not required to report one, and the placeholder is not an
 * identity: two different hosts would both carry it, and it is not a usable
 * Wake-on-LAN target. Treat it the same as no MAC at all.
 */
inline bool is_usable_mac(const std::string& mac) {
    return !mac_hex_digits(mac).empty() && !is_placeholder_mac(mac);
}

inline bool hosts_match(const Host& lhs, const Host& rhs) {
    if (is_usable_mac(lhs.mac) && is_usable_mac(rhs.mac))
        return lhs.mac == rhs.mac;

    // remoteAddress is the WAN address, which every host behind one NAT
    // shares, so it can only decide when a LAN address is missing.
    if (!lhs.address.empty() && !rhs.address.empty())
        return lhs.address == rhs.address;

    for (const auto& address : lhs.connection_addresses()) {
        if (rhs.has_address(address))
            return true;
    }

    return false;
}

/**
 * The host a forwarder launch refers to, or nullptr.
 *
 * Forwarders used to be built with the placeholder as --host. It cannot match
 * by MAC: the host may have stored its real MAC since, and with several hosts
 * it does not say which one is meant. The only safe answer is the only host.
 */
inline const Host* find_forwarder_host(const std::vector<Host>& hosts,
                                       const std::string& mac,
                                       const std::string& ip) {
    const bool placeholder = is_placeholder_mac(mac);
    for (const auto& host : hosts) {
        if ((!placeholder && host.mac == mac) || host.has_address(ip))
            return &host;
    }

    return placeholder && hosts.size() == 1 ? &hosts.front() : nullptr;
}

class Settings : public Singleton<Settings> {
  public:
    [[nodiscard]] std::string working_dir() const { return m_working_dir; }

    void set_working_dir(const std::string& working_dir);

    [[nodiscard]] std::string launch_path() const { return m_launch_path; }
    void set_launch_path(const std::string& launch_path) { m_launch_path = launch_path; }

    [[nodiscard]] std::string key_dir() const { return m_key_dir; }

    [[nodiscard]] std::string boxart_dir() const { return m_boxart_dir; }

    [[nodiscard]] std::string log_path() const { return m_log_path; }

    [[nodiscard]] std::string gamepad_mapping_path() const { return m_gamepad_mapping_path; }

    [[nodiscard]] std::vector<Host> hosts() const { return m_hosts; }

    void add_host(const Host& host);
    void remove_host(const Host& host);

    void add_favorite(const Host& host, const App& app);
    void remove_favorite(const Host& host, int app_id);
    bool is_favorite(const Host& host, int app_id);
    bool has_any_favorite();

    [[nodiscard]] int resolution() const { return m_resolution; }
    void set_resolution(int resolution) { m_resolution = resolution; }

    [[nodiscard]] int native_resolution_scale() const {
        return m_native_resolution_scale;
    }
    void set_native_resolution_scale(int native_resolution_scale) {
        switch (native_resolution_scale) {
        case 50:
        case 75:
        case 100:
        case 200:
            m_native_resolution_scale = native_resolution_scale;
            break;
        default:
            m_native_resolution_scale = 100;
            break;
        }
    }

    [[nodiscard]] int fps() const { return m_fps; }
    void set_fps(int fps) { m_fps = fps; }

    [[nodiscard]] VideoCodec video_codec() const { return m_video_codec; }
    void set_video_codec(VideoCodec video_codec) { m_video_codec = video_codec; }

    [[nodiscard]] AudioBackend audio_backend() const { return m_audio_backend; }
    void set_audio_backend(AudioBackend audio_backend) { m_audio_backend = audio_backend; }

    [[nodiscard]] int bitrate() const { return m_bitrate; }
    void set_bitrate(int bitrate) { m_bitrate = bitrate; }

    [[nodiscard]] bool request_hdr() const { 
#ifdef SUPPORT_HDR
        return m_enable_hdr; 
#else
        return false; 
#endif
    }
    void set_request_hdr(bool request_hdr) { m_enable_hdr = request_hdr; }

    [[nodiscard]] bool upscaling() const {
#ifdef SUPPORT_UPSCALING
        return m_upscaling_mode != UPSCALING_OFF;
#else
        return false;
#endif
    }
    void set_upscaling(bool upscaling) {
#if defined(PLATFORM_APPLE) && !defined(PLATFORM_TVOS)
        m_upscaling_mode = upscaling ? UPSCALING_METALFX : UPSCALING_OFF;
#else
        m_upscaling_mode = upscaling ? UPSCALING_FSR1 : UPSCALING_OFF;
#endif
    }
    [[nodiscard]] UpscalingMode upscaling_mode() const {
#ifdef SUPPORT_UPSCALING
#if defined(PLATFORM_TVOS)
        return m_upscaling_mode == UPSCALING_OFF ? UPSCALING_OFF : UPSCALING_FSR1;
#else
        return m_upscaling_mode;
#endif
#else
        return UPSCALING_OFF;
#endif
    }
    void set_upscaling_mode(UpscalingMode mode) {
#if defined(PLATFORM_APPLE) && !defined(PLATFORM_TVOS)
        if (mode == UPSCALING_METALFX || mode == UPSCALING_FSR1)
            m_upscaling_mode = mode;
        else
            m_upscaling_mode = UPSCALING_OFF;
#else
        m_upscaling_mode = mode == UPSCALING_OFF ? UPSCALING_OFF : UPSCALING_FSR1;
#endif
    }

        [[nodiscard]] bool dithering() const {
        #ifdef SUPPORT_UPSCALING
            return m_enable_dithering;
        #else
            return false;
        #endif
        }
        void set_dithering(bool dithering) { m_enable_dithering = dithering; }

        [[nodiscard]] float dithering_strength() const {
        #ifdef SUPPORT_UPSCALING
            return static_cast<float>(m_dithering_strength);
        #else
            return 3.0f;
        #endif
        }
        void set_dithering_strength(float strength) {
            if (strength < 1.0f)
                strength = 1.0f;
            else if (strength > 10.0f)
                strength = 10.0f;

            m_dithering_strength = static_cast<int>(strength + 0.5f);
        }

        [[nodiscard]] bool rcas() const {
        #ifdef SUPPORT_UPSCALING
            return m_enable_rcas;
        #else
            return false;
        #endif
        }
        void set_rcas(bool rcas) { m_enable_rcas = rcas; }

        [[nodiscard]] float rcas_strength() const {
        #ifdef SUPPORT_UPSCALING
            return static_cast<float>(m_rcas_strength) / 100.0f;
        #else
            return 0.2f;
        #endif
        }
        void set_rcas_strength(float strength) {
            if (strength < 0.0f)
                strength = 0.0f;
            else if (strength > 1.0f)
                strength = 1.0f;

            m_rcas_strength = static_cast<int>(strength * 100.0f);
        }

    [[nodiscard]] bool click_by_tap() const { return m_click_by_tap; }
    void set_click_by_tap(bool click_by_tap) { m_click_by_tap = click_by_tap; }

    void set_decoder_threads(int decoder_threads) { m_decoder_threads = decoder_threads; }
    [[nodiscard]] int decoder_threads() const { return m_decoder_threads; }

    void set_frames_queue_size(int frames_queue_size) { m_frames_queue_size = frames_queue_size; }
    [[nodiscard]] int frames_queue_size() const { return m_frames_queue_size; }

    void set_sops(bool sops) { m_sops = sops; }
    [[nodiscard]] bool sops() const { return m_sops; }

    void set_play_audio(bool play_audio) { m_play_audio = play_audio; }
    [[nodiscard]] bool play_audio() const { return m_play_audio; }

    void set_write_log(bool write_log) { m_write_log = write_log; }
    [[nodiscard]] bool write_log() const { return m_write_log; }

    void set_stream_stats_mode(StreamStatsMode mode) { m_stream_stats_mode = mode; }
    [[nodiscard]] StreamStatsMode stream_stats_mode() const { return m_stream_stats_mode; }

    void set_power_profile(PowerProfile profile) { m_power_profile = profile; }
    [[nodiscard]] PowerProfile power_profile() const { return m_power_profile; }

    void set_swap_ui_keys(bool swap_ui_keys) { m_swap_ui_keys = swap_ui_keys; }
    [[nodiscard]] bool swap_ui_keys() const { return m_swap_ui_keys; }

    void set_swap_joycon_stick_to_dpad(bool value) { m_swap_joycon_stick_to_dpad = value; }
    [[nodiscard]] bool swap_joycon_stick_to_dpad() const { return m_swap_joycon_stick_to_dpad; }

    void set_swap_mouse_keys(bool swap_mouse_keys) { m_swap_mouse_keys = swap_mouse_keys; }
    [[nodiscard]] bool touchscreen_mouse_mode() const { return m_touchscreen_mouse_mode; }

    void set_touchscreen_mouse_mode(bool touchscreen_mouse_mode) { m_touchscreen_mouse_mode = touchscreen_mouse_mode; }
    [[nodiscard]] bool swap_mouse_keys() const { return m_swap_mouse_keys; }

    void set_swap_mouse_scroll(bool swap_mouse_scroll) { m_swap_mouse_scroll = swap_mouse_scroll; }
    [[nodiscard]] bool swap_mouse_scroll() const { return m_swap_mouse_scroll; }

    void set_guide_key_options(KeyComboOptions options) { m_guide_key_options = std::move(options); }
    [[nodiscard]] KeyComboOptions guide_key_options() const { return m_guide_key_options; }

    void set_overlay_options(KeyComboOptions options) { m_overlay_options = std::move(options); }
    [[nodiscard]] KeyComboOptions overlay_options() const { return m_overlay_options; }

    void set_mouse_input_options(KeyComboOptions options) { m_mouse_input_options = std::move(options); }
    [[nodiscard]] KeyComboOptions mouse_input_options() const { return m_mouse_input_options; }

    void set_disconnect_options(KeyComboOptions options) { m_disconnect_options = std::move(options); }
    [[nodiscard]] KeyComboOptions disconnect_options() const { return m_disconnect_options; }

    void set_volume_amplification(bool allow) { m_volume_amplification = allow; }
    [[nodiscard]] bool get_volume_amplification() const { return m_volume_amplification; }

    void set_volume(int volume) { m_volume = volume; }
    [[nodiscard]] int get_volume() const { return m_volume; }

    void set_use_hw_decoding(bool hw_decoding) { m_use_hw_decoding = hw_decoding; }
    [[nodiscard]] bool use_hw_decoding() const {
#if defined(__SWITCH2__) || (defined(__linux__) && defined(PLATFORM_DESKTOP))
        return m_use_hw_decoding;
#else
        return true;
#endif
    }

    void set_keyboard_type(KeyboardType type) { m_keyboard_type = type; }
    [[nodiscard]] KeyboardType get_keyboard_type() const { return m_keyboard_type; }

    void set_overlay_system_button(ButtonOverrideType type) { m_overlay_system_button = type; }
    [[nodiscard]] ButtonOverrideType get_overlay_system_button() const { return m_overlay_system_button; }

    void set_guide_system_button(ButtonOverrideType type) { m_guide_system_button = type; }
    [[nodiscard]] ButtonOverrideType get_guide_system_button() const { return m_guide_system_button; }

    void set_keyboard_fingers(int fingers) { m_keyboard_fingers = fingers; }
    [[nodiscard]] int get_keyboard_fingers() const { return m_keyboard_fingers; }

    void set_keyboard_locale(int locale) { m_keyboard_locale = locale; }
    [[nodiscard]] int get_keyboard_locale() const { return m_keyboard_locale; }

    void set_rumble_force(float rumble_force) { m_rumble_force = int(rumble_force * 100); }
    [[nodiscard]] float get_rumble_force() const { return float(m_rumble_force) / 100.f; }

    void set_mouse_speed_multiplier(int mouse_speed_multiplier);
    [[nodiscard]] int get_mouse_speed_multiplier() const { return m_mouse_speed_multiplier; }

    void set_mouse_scroll_multiplier(int percent);
    [[nodiscard]] float get_mouse_scroll_multiplier() const { return m_mouse_scroll_multiplier / 100.0f; }

    void set_deadzone_stick_left(float deadzone) { m_deadzone_stick_left = deadzone; }
    [[nodiscard]] float get_deadzone_stick_left() const { return m_deadzone_stick_left; }

    void set_deadzone_stick_right(float deadzone) { m_deadzone_stick_right = deadzone; }
    [[nodiscard]] float get_deadzone_stick_right() const { return m_deadzone_stick_right; }

    int get_current_mapping_layout();
    void set_current_mapping_layout(int layout) { m_current_mapping_layout = layout; }
#ifdef __SWITCH__
    const brls::HalfJoyConMapping& get_halfcon_mapping(brls::HalfJoyConSide side) const;
    void set_halfcon_mapping(brls::HalfJoyConSide side, const brls::HalfJoyConMapping& mapping);
#endif

    std::vector<KeyMappingLayout>* get_mapping_laouts() { return &m_mapping_laouts; }

    void load();
    void save();

  private:
    std::string m_working_dir;
    std::string m_launch_path;
    std::string m_key_dir;
    std::string m_boxart_dir;
    std::string m_log_path;
    std::string m_gamepad_mapping_path;

    std::vector<Host> m_hosts;
    int m_resolution = 720;
    int m_native_resolution_scale = 100;
    int m_fps = 60;
#if defined(__PSV__) || defined(__SWITCH2__)
    VideoCodec m_video_codec = H264;
#else
    VideoCodec m_video_codec = H265;
#endif
#ifdef __SWITCH__
    AudioBackend m_audio_backend = AUDREN;
#else
    AudioBackend m_audio_backend = SDL;
#endif
    int m_bitrate = 10000;
    bool m_enable_hdr = false;
    UpscalingMode m_upscaling_mode = UPSCALING_OFF;
    bool m_enable_dithering = false;
    int m_dithering_strength = 3;
    bool m_enable_rcas = true;
    int m_rcas_strength = 20;
    bool m_click_by_tap = false;
    int m_decoder_threads = 4;
    int m_frames_queue_size = 3;
    bool m_sops = false;
    bool m_play_audio = false;
    bool m_write_log = false;
    StreamStatsMode m_stream_stats_mode = StreamStatsMode::OFF;
    PowerProfile m_power_profile = PowerProfile::AUTO;
    bool m_swap_ui_keys = false;
    bool m_swap_joycon_stick_to_dpad = false;
    bool m_touchscreen_mouse_mode = false;
    bool m_swap_mouse_keys = false;
    bool m_swap_mouse_scroll = false;
    int m_rumble_force = 100;
    int m_volume = 100;
    bool m_use_hw_decoding = true;
    KeyboardType m_keyboard_type = COMPACT;
    ButtonOverrideType m_overlay_system_button = ButtonOverrideType::NONE;
    ButtonOverrideType m_guide_system_button = ButtonOverrideType::NONE;
    int m_keyboard_fingers = 3;
    int m_keyboard_locale = 0;
    bool m_volume_amplification = false;
    int m_mouse_speed_multiplier               = 34;
    int m_mouse_scroll_multiplier              = 100;
    int m_current_mapping_layout               = 0;
#ifdef __SWITCH__
    std::array<brls::HalfJoyConMapping, 2> m_halfcon_mappings
        = { brls::defaultHalfJoyConMapping(brls::HalfJoyConSide::LEFT),
              brls::defaultHalfJoyConMapping(brls::HalfJoyConSide::RIGHT) };
#endif
    std::vector<KeyMappingLayout> m_mapping_laouts;
    KeyComboOptions m_guide_key_options {
        .holdTime = 0,
        .buttons  = { },
    };
    KeyComboOptions m_overlay_options {
        .holdTime = 0,
        .buttons  = { brls::ControllerButton::BUTTON_BACK, brls::ControllerButton::BUTTON_START },
    };
    KeyComboOptions m_mouse_input_options{
        .holdTime = 0,
        .buttons = {},
    };
    KeyComboOptions m_disconnect_options{
        .holdTime = 0,
        .buttons = {},
    };

    float m_deadzone_stick_left = 0;
    float m_deadzone_stick_right = 0;

    void loadBaseLayouts();
};
