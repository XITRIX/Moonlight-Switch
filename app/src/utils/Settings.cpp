#include "Settings.hpp"
#include "BoxArtManager.hpp"
#include <jansson.h>
#include <algorithm>
#include <cstring>
#include <iomanip>
#include <climits>
#include <filesystem>
#ifdef __SWITCH__
#include <borealis/platforms/switch/switch_input.hpp>
#endif

using namespace brls;
using namespace brls::literals;

namespace {
namespace fs = std::filesystem;

Host* find_host(std::vector<Host>& hosts, const Host& target) {
    auto it = std::find_if(hosts.begin(), hosts.end(), [target](const Host& host) {
        return hosts_match(host, target);
    });
    return it != hosts.end() ? &(*it) : nullptr;
}

const Host* find_host(const std::vector<Host>& hosts, const Host& target) {
    auto it = std::find_if(hosts.begin(), hosts.end(), [target](const Host& host) {
        return hosts_match(host, target);
    });
    return it != hosts.end() ? &(*it) : nullptr;
}

void merge_host(Host& target, const Host& source) {
    if (!source.address.empty())
        target.address = source.address;
    if (!source.remoteAddress.empty())
        target.remoteAddress = source.remoteAddress;
    if (!source.hostname.empty())
        target.hostname = source.hostname;
    if (!source.mac.empty())
        target.mac = source.mac;
    if (!source.serverCert.empty())
        target.serverCert = source.serverCert;
}

std::string make_preferred_path(const fs::path& path) {
    auto preferred = path;
    preferred.make_preferred();
    return preferred.string();
}

std::string settings_file_path(const std::string& working_dir) {
    return make_preferred_path(fs::path(working_dir) / "settings.json");
}

ButtonOverrideType system_button_type(json_int_t value)
{
#ifdef __SWITCH2__
    constexpr auto last = ButtonOverrideType::CHAT;
#else
    constexpr auto last = ButtonOverrideType::HOME;
#endif
    return value >= 0 && value <= static_cast<int>(last) ? static_cast<ButtonOverrideType>(value)
                                                         : ButtonOverrideType::NONE;
}
}

std::string getVideoCodecName(VideoCodec codec) {
    switch (codec) {
        case H264:
            return "settings/h264"_i18n;
        case H265:
            return "settings/h265"_i18n;
        case AV1:
            return "settings/av1"_i18n;
        default:
            return "settings/h264"_i18n;
    }
}

void Settings::set_working_dir(const std::string& working_dir) {
    const fs::path base_path = fs::path(working_dir).make_preferred();

    m_working_dir = base_path.string();
    m_key_dir = make_preferred_path(base_path / "key");
    m_boxart_dir = make_preferred_path(base_path / "boxart");
    m_log_path = make_preferred_path(base_path / "log.log");
    m_gamepad_mapping_path =
            make_preferred_path(base_path / "gamepad_mapping_v1.2.0.json");

    std::error_code error;
    fs::create_directories(base_path, error);
    fs::create_directories(fs::path(m_key_dir), error);
    fs::create_directories(fs::path(m_boxart_dir), error);
    
    load();
}

void Settings::add_host(const Host& host) {
    if (Host* existing = find_host(m_hosts, host)) {
        merge_host(*existing, host);
    } else if (!host.preferred_address().empty() && !host.mac.empty()) {
        m_hosts.push_back(host);
    }

    save();
}

void Settings::remove_host(const Host& host) {
    auto it = std::find_if(m_hosts.begin(), m_hosts.end(), [host](const Host& item) {
        return hosts_match(item, host);
    });
    
    if (it != m_hosts.end()) {
        BoxArtManager::instance().remove_host(*it);
        m_hosts.erase(it);
        save();
    }
}

void Settings::add_favorite(const Host& host, const App& app) {
    if (Host* existing = find_host(m_hosts, host)) {
        auto app_it = std::find_if(existing->favorites.begin(), existing->favorites.end(), [app](auto h){
            return h.app_id == app.app_id;
        });

        if (app_it != existing->favorites.end()) {
            existing->favorites.erase(app_it);
        }
        
        existing->favorites.push_back(app);
        save();
    }
}

void Settings::remove_favorite(const Host& host, int app_id) {
    if (Host* existing = find_host(m_hosts, host)) {
        auto app_it = std::find_if(existing->favorites.begin(), existing->favorites.end(), [app_id](auto h){
            return h.app_id == app_id;
        });

        if (app_it != existing->favorites.end()) {
            existing->favorites.erase(app_it);
            save();
        }
    }
}

bool Settings::is_favorite(const Host& host, int app_id) {
    if (const Host* existing = find_host(m_hosts, host)) {
        auto app_it = std::find_if(existing->favorites.begin(), existing->favorites.end(), [app_id](auto h){
            return h.app_id == app_id;
        });

        if (app_it != existing->favorites.end()) {
            return true;
        }
    }

    return false;
}

bool Settings::has_any_favorite() {
    return std::any_of(m_hosts.begin(), m_hosts.end(), [&](const auto &item) {
        return !item.favorites.empty();
    });
}

void Settings::set_mouse_speed_multiplier(int mouse_speed_multiplier)
{
    m_mouse_speed_multiplier = std::clamp(mouse_speed_multiplier, 0, 100);
#ifdef __SWITCH2__
    auto* input = static_cast<brls::SwitchInputManager*>(Application::getPlatform()->getInputManager());
    input->setJoyConMouseCursorSpeed(m_mouse_speed_multiplier / 100.0f * 1.5f + 0.5f);
#endif
}

void Settings::set_mouse_scroll_multiplier(int percent)
{
    m_mouse_scroll_multiplier = std::clamp(percent, 10, 200);
#ifdef __SWITCH2__
    auto* input = static_cast<brls::SwitchInputManager*>(Application::getPlatform()->getInputManager());
    input->setMouseScrollSensitivity(get_mouse_scroll_multiplier());
#endif
}

void Settings::load() {
    loadBaseLayouts();

    json_t* root = json_load_file(settings_file_path(m_working_dir).c_str(), 0, nullptr);

    if (root && json_typeof(root) == JSON_OBJECT)
    {
#ifdef __SWITCH__
        if (json_t* half = json_object_get(root, "halfcon_mapping"))
        {
            if (json_integer_value(json_object_get(half, "version")) == 1)
            {
                const char* names[] = { "left", "right" };
                for (int side = 0; side < 2; ++side)
                {
                    json_t* bindings = json_object_get(half, names[side]);
                    for (size_t key = 0; key < m_halfcon_mappings[side].size(); ++key)
                    {
                        json_t* value = json_array_get(bindings, key);
                        if (json_is_integer(value))
                        {
                            const auto action = json_integer_value(value);
                            if (action >= -1 && action < brls::BUTTON_NAV_UP)
                                m_halfcon_mappings[side][key] = static_cast<int>(action);
                        }
                    }
                }
            }
        }
#endif
        if (json_t* hosts = json_object_get(root, "hosts"))
        {
            size_t size = json_array_size(hosts);
            for (size_t i = 0; i < size; i++)
            {
                if (json_t* json = json_array_get(hosts, i))
                {
                    if (json_typeof(json) == JSON_OBJECT) {
                        Host host;
                        
                        if (json_t* address = json_object_get(json, "address")) {
                            if (json_typeof(address) == JSON_STRING) {
                                host.address = json_string_value(address);
                            }
                        }

                        if (json_t* remoteAddress = json_object_get(json, "remote_address")) {
                            if (json_typeof(remoteAddress) == JSON_STRING) {
                                host.remoteAddress = json_string_value(remoteAddress);
                            }
                        } else if (json_t* legacyRemoteAddress = json_object_get(json, "remoteAddress")) {
                            if (json_typeof(legacyRemoteAddress) == JSON_STRING) {
                                host.remoteAddress = json_string_value(legacyRemoteAddress);
                            }
                        }
                        
                        if (json_t* hostname = json_object_get(json, "hostname")) {
                            if (json_typeof(hostname) == JSON_STRING) {
                                host.hostname = json_string_value(hostname);
                            }
                        }
                        
                        if (json_t* mac = json_object_get(json, "mac")) {
                            if (json_typeof(mac) == JSON_STRING) {
                                host.mac = json_string_value(mac);
                            }
                        }

                        if (json_t* serverCert = json_object_get(json, "server_cert")) {
                            if (json_typeof(serverCert) == JSON_STRING) {
                                host.serverCert = json_string_value(serverCert);
                            }
                        }

                        if (json_t* favorites = json_object_get(json, "favorites")) {
                            size_t size = json_array_size(favorites);
                            for (size_t i = 0; i < size; i++) {
                                if (json_t* json = json_array_get(favorites, i)) {
                                    if (json_typeof(json) == JSON_OBJECT) {
                                        App app;

                                        if (json_t* name = json_object_get(json, "name")) {
                                            if (json_typeof(name) == JSON_STRING) {
                                                app.name = json_string_value(name);
                                            }
                                        }

                                        if (json_t* id = json_object_get(json, "id")) {
                                            if (json_typeof(id) == JSON_INTEGER) {
                                                app.app_id = (int)json_integer_value(id);
                                            }
                                        }
                                        
                                        host.favorites.push_back(app);
                                    }
                                }
                            }
                        }
                        
                        m_hosts.push_back(host);
                    }
                }
            }
        }

        if (json_t* settings = json_object_get(root, "settings")) {
            if (json_t* resolution = json_object_get(settings, "resolution")) {
                if (json_typeof(resolution) == JSON_INTEGER) {
                    m_resolution = (int)json_integer_value(resolution);
                }
            }

            if (json_t* native_resolution_scale = json_object_get(settings, "native_resolution_scale")) {
                if (json_typeof(native_resolution_scale) == JSON_INTEGER) {
                    set_native_resolution_scale((int)json_integer_value(native_resolution_scale));
                }
            }
            
            if (json_t* fps = json_object_get(settings, "fps")) {
                if (json_typeof(fps) == JSON_INTEGER) {
                    m_fps = (int)json_integer_value(fps);
                }
            }

#ifdef __SWITCH2__
            if (json_t* fps = json_object_get(settings, "fps_before_2160p")) {
                if (json_typeof(fps) == JSON_INTEGER) {
                    m_fps_before_2160p = (int)json_integer_value(fps);
                }
            }
#endif
            
            if (json_t* video_codec = json_object_get(settings, "video_codec")) {
                if (json_typeof(video_codec) == JSON_INTEGER) {
                    m_video_codec = (VideoCodec)json_integer_value(video_codec);
                }
            }

            if (json_t* audio_backend = json_object_get(settings, "audio_backend")) {
                if (json_typeof(audio_backend) == JSON_INTEGER) {
                    m_audio_backend = (AudioBackend)json_integer_value(audio_backend);
                }
            }

#ifdef __SWITCH__
            m_audio_backend = AUDREN;
#endif

            if (json_t* bitrate = json_object_get(settings, "bitrate")) {
                if (json_typeof(bitrate) == JSON_INTEGER) {
                    m_bitrate = (int)json_integer_value(bitrate);
                }
            }

            if (json_t* enable_hdr = json_object_get(settings, "enable_hdr")) {
                m_enable_hdr = json_typeof(enable_hdr) == JSON_TRUE;
            }

            if (json_t* enable_upscaling = json_object_get(settings, "enable_upscaling")) {
                set_upscaling(json_typeof(enable_upscaling) == JSON_TRUE);
            }

            if (json_t* upscaling_mode = json_object_get(settings, "upscaling_mode")) {
                if (json_typeof(upscaling_mode) == JSON_INTEGER) {
                    set_upscaling_mode((UpscalingMode)json_integer_value(upscaling_mode));
                }
            }

            if (json_t* enable_dithering = json_object_get(settings, "enable_dithering")) {
                m_enable_dithering = json_typeof(enable_dithering) == JSON_TRUE;
            }

            if (json_t* dithering_strength = json_object_get(settings, "dithering_strength")) {
                if (json_typeof(dithering_strength) == JSON_INTEGER) {
                    m_dithering_strength = std::clamp((int)json_integer_value(dithering_strength), 1, 10);
                }
            }

            if (json_t* enable_rcas = json_object_get(settings, "enable_rcas")) {
                m_enable_rcas = json_typeof(enable_rcas) == JSON_TRUE;
            }

            if (json_t* rcas_strength = json_object_get(settings, "rcas_strength")) {
                if (json_typeof(rcas_strength) == JSON_INTEGER) {
                    m_rcas_strength = std::clamp((int)json_integer_value(rcas_strength), 0, 100);
                }
            }

            if (json_t* click_by_tap = json_object_get(settings, "click_by_tap")) {
                m_click_by_tap = json_typeof(click_by_tap) == JSON_TRUE;
            }
            
            if (json_t* decoder_threads = json_object_get(settings, "decoder_threads")) {
                if (json_typeof(decoder_threads) == JSON_INTEGER) {
                    m_decoder_threads = (int)json_integer_value(decoder_threads);
                }
            }

            if (json_t* frames_queue_size = json_object_get(settings, "frames_queue_size")) {
                if (json_typeof(frames_queue_size) == JSON_INTEGER) {
                    m_frames_queue_size = (int)json_integer_value(frames_queue_size);

                    // SANITY CHECK, APP WILL CRASH OTHERWISE
                    if (m_frames_queue_size < 1) m_frames_queue_size = 1;
                }
            }

            if (json_t* hw_decoding = json_object_get(settings, "use_hw_decoding")) {
                m_use_hw_decoding = json_typeof(hw_decoding) == JSON_TRUE;
            }

            if (json_t* sops = json_object_get(settings, "sops")) {
                m_sops = json_typeof(sops) == JSON_TRUE;
            }
            
            if (json_t* play_audio = json_object_get(settings, "play_audio")) {
                m_play_audio = json_typeof(play_audio) == JSON_TRUE;
            }
            
            if (json_t* write_log = json_object_get(settings, "write_log")) {
                m_write_log = json_typeof(write_log) == JSON_TRUE;
            }
            
            if (json_t* stream_stats = json_object_get(settings, "stream_stats")) {
                if (json_typeof(stream_stats) == JSON_INTEGER) {
                    auto mode = json_integer_value(stream_stats);
                    if (mode >= (int)StreamStatsMode::OFF && mode <= (int)StreamStatsMode::DETAILED)
                        m_stream_stats_mode = (StreamStatsMode)mode;
                }
            }

            if (json_t* power_profile = json_object_get(settings, "power_profile")) {
                if (json_typeof(power_profile) == JSON_INTEGER) {
                    auto profile = json_integer_value(power_profile);
                    if (profile >= (int)PowerProfile::AUTO && profile <= (int)PowerProfile::PERFORMANCE)
                        m_power_profile = (PowerProfile)profile;
                }
            }

            if (json_t* swap_ui_keys = json_object_get(settings, "swap_ui_keys")) {
                m_swap_ui_keys = json_typeof(swap_ui_keys) == JSON_TRUE;
            }

            if (json_t* swap_joycon_stick_to_dpad = json_object_get(settings, "swap_joycon_stick_to_dpad")) {
                m_swap_joycon_stick_to_dpad = json_typeof(swap_joycon_stick_to_dpad) == JSON_TRUE;
            }

            if (json_t* touchscreen_mouse_mode = json_object_get(settings, "touchscreen_mouse_mode")) {
                m_touchscreen_mouse_mode = json_typeof(touchscreen_mouse_mode) == JSON_TRUE;
            }
            
            if (json_t* swap_mouse_keys = json_object_get(settings, "swap_mouse_keys")) {
                m_swap_mouse_keys = json_typeof(swap_mouse_keys) == JSON_TRUE;
            }
            
            if (json_t* swap_mouse_scroll = json_object_get(settings, "swap_mouse_scroll")) {
                m_swap_mouse_scroll = json_typeof(swap_mouse_scroll) == JSON_TRUE;
            }
            
            if (json_t* volume_amplification = json_object_get(settings, "volume_amplification")) {
                m_volume_amplification = json_typeof(volume_amplification) == JSON_TRUE;
            }
            
            if (json_t* stream_volume = json_object_get(settings, "stream_volume")) {
                if (json_typeof(stream_volume) == JSON_INTEGER) {
                    m_volume = (int)json_integer_value(stream_volume);
                }
            }
            
            if (json_t* overlay_hold_time = json_object_get(settings, "overlay_hold_time")) {
                if (json_typeof(overlay_hold_time) == JSON_INTEGER) {
                    m_overlay_options.holdTime = (int)json_integer_value(overlay_hold_time);
                }
            }
            
            if (json_t* mouse_input_hold_time = json_object_get(settings, "mouse_input_hold_time")) {
                if (json_typeof(mouse_input_hold_time) == JSON_INTEGER) {
                    m_mouse_input_options.holdTime = (int)json_integer_value(mouse_input_hold_time);
                }
            }

            if (json_t* disconnect_hold_time = json_object_get(settings, "disconnect_hold_time")) {
                if (json_typeof(disconnect_hold_time) == JSON_INTEGER) {
                    m_disconnect_options.holdTime = (int)json_integer_value(disconnect_hold_time);
                }
            }
            
            if (json_t* mouse_speed_multiplier = json_object_get(settings, "mouse_speed_multiplier")) {
                if (json_typeof(mouse_speed_multiplier) == JSON_INTEGER) {
                    m_mouse_speed_multiplier = (int)json_integer_value(mouse_speed_multiplier);
                }
            }

            if (json_t* mouse_scroll_multiplier = json_object_get(settings, "mouse_scroll_multiplier")) {
                if (json_typeof(mouse_scroll_multiplier) == JSON_INTEGER) {
                    set_mouse_scroll_multiplier(static_cast<int>(json_integer_value(mouse_scroll_multiplier)));
                }
            }

            if (json_t* deadzone_stick_left = json_object_get(settings, "deadzone_stick_left")) {
                if (json_typeof(deadzone_stick_left) == JSON_INTEGER) {
                    m_deadzone_stick_left = (float)json_integer_value(deadzone_stick_left) / 100.f;
                }
            }

            if (json_t* deadzone_stick_right = json_object_get(settings, "deadzone_stick_right")) {
                if (json_typeof(deadzone_stick_right) == JSON_INTEGER) {
                    m_deadzone_stick_right = (float)json_integer_value(deadzone_stick_right) / 100.f;
                }
            }
            
            if (json_t* rumble_force = json_object_get(settings, "rumble_force")) {
                if (json_typeof(rumble_force) == JSON_INTEGER) {
                    m_rumble_force = (int)json_integer_value(rumble_force);
                }
            }

            if (json_t* current_mapping_layout = json_object_get(settings, "current_mapping_layout")) {
                if (json_typeof(current_mapping_layout) == JSON_INTEGER) {
                    m_current_mapping_layout = (int)json_integer_value(current_mapping_layout);
                }
            }

            if (json_t* keyboard_type = json_object_get(settings, "keyboard_type")) {
                if (json_typeof(keyboard_type) == JSON_INTEGER) {
                    m_keyboard_type = (KeyboardType)json_integer_value(keyboard_type);
                }
            }

            if (json_t* keyboard_fingers = json_object_get(settings, "keyboard_fingers")) {
                if (json_typeof(keyboard_fingers) == JSON_INTEGER) {
                    m_keyboard_fingers = json_integer_value(keyboard_fingers);
                }
            }

            if (json_t* overlay_system_button = json_object_get(settings, "overlay_system_button")) {
                if (json_typeof(overlay_system_button) == JSON_INTEGER) {
                    m_overlay_system_button = system_button_type(json_integer_value(overlay_system_button));
                }
            }

            if (json_t* guide_system_button = json_object_get(settings, "guide_system_button")) {
                if (json_typeof(guide_system_button) == JSON_INTEGER) {
                    m_guide_system_button = system_button_type(json_integer_value(guide_system_button));
                }
            }

            if (json_t* buttons = json_object_get(settings, "overlay_buttons")) {
                m_overlay_options.buttons.clear();
                size_t size = json_array_size(buttons);
                for (size_t i = 0; i < size; i++) {
                    if (json_t* j_button = json_array_get(buttons, i)) {
                        brls::ControllerButton button;
                        if (json_typeof(j_button) == JSON_INTEGER) {
                            button = (brls::ControllerButton)json_integer_value(j_button);
                            m_overlay_options.buttons.push_back(button);
                        }
                    }
                }
            }
            
            if (json_t* buttons = json_object_get(settings, "mouse_input_buttons")) {
                m_mouse_input_options.buttons.clear();
                size_t size = json_array_size(buttons);
                for (size_t i = 0; i < size; i++) {
                    if (json_t* j_button = json_array_get(buttons, i)) {
                        brls::ControllerButton button;
                        if (json_typeof(j_button) == JSON_INTEGER) {
                            button = (brls::ControllerButton)json_integer_value(j_button);
                            m_mouse_input_options.buttons.push_back(button);
                        }
                    }
                }
            }

            if (json_t* buttons = json_object_get(settings, "disconnect_buttons")) {
                m_disconnect_options.buttons.clear();
                size_t size = json_array_size(buttons);
                for (size_t i = 0; i < size; i++) {
                    if (json_t* j_button = json_array_get(buttons, i)) {
                        brls::ControllerButton button;
                        if (json_typeof(j_button) == JSON_INTEGER) {
                            button = (brls::ControllerButton)json_integer_value(j_button);
                            m_disconnect_options.buttons.push_back(button);
                        }
                    }
                }
            }
            
            if (json_t* buttons = json_object_get(settings, "guide_key_buttons")) {
                m_guide_key_options.buttons.clear();
                size_t size = json_array_size(buttons);
                for (size_t i = 0; i < size; i++) {
                    if (json_t* j_button = json_array_get(buttons, i)) {
                        brls::ControllerButton button;
                        if (json_typeof(j_button) == JSON_INTEGER) {
                            button = (brls::ControllerButton)json_integer_value(j_button);
                            m_guide_key_options.buttons.push_back(button);
                        }
                    }
                }
            }
        }

        if (json_t* layouts = json_object_get(root, "mapping_layouts")) {
            size_t size = json_array_size(layouts);
            for (size_t i = 0; i < size; i++) {
                if (json_t* json = json_array_get(layouts, i)) {
                    if (json_typeof(json) == JSON_OBJECT) {
                        KeyMappingLayout layout;
                        layout.editable = true;

                        if (json_t* title = json_object_get(json, "title")) {
                            if (json_typeof(title) == JSON_STRING) {
                                layout.title = json_string_value(title);
                            }
                        }

                        if (json_t* mapping = json_object_get(json, "mapping")) {
                            const char *key;
                            json_t *value;
                            json_object_foreach(mapping, key, value) {
                                if (json_typeof(value) == JSON_STRING) {
                                    layout.mapping[std::atoi(key)] = std::atoi(json_string_value(value));
                                }
                            }
                        }

                        m_mapping_laouts.push_back(layout);
                    }
                }
            }
        }
        
        json_decref(root);
    }
    set_mouse_speed_multiplier(m_mouse_speed_multiplier);
    set_mouse_scroll_multiplier(m_mouse_scroll_multiplier);
#ifdef __SWITCH__
    set_halfcon_mapping(brls::HalfJoyConSide::LEFT, m_halfcon_mappings[0]);
    set_halfcon_mapping(brls::HalfJoyConSide::RIGHT, m_halfcon_mappings[1]);
#endif
}

void Settings::reset_to_defaults() {
    Settings defaults;
    m_resolution = defaults.m_resolution;
    m_native_resolution_scale = defaults.m_native_resolution_scale;
    m_fps = defaults.m_fps;
#ifdef __SWITCH2__
    m_fps_before_2160p = defaults.m_fps_before_2160p;
#endif
    m_video_codec = defaults.m_video_codec;
    m_audio_backend = defaults.m_audio_backend;
    m_bitrate = defaults.m_bitrate;
    m_enable_hdr = defaults.m_enable_hdr;
    m_upscaling_mode = defaults.m_upscaling_mode;
    m_enable_dithering = defaults.m_enable_dithering;
    m_dithering_strength = defaults.m_dithering_strength;
    m_enable_rcas = defaults.m_enable_rcas;
    m_rcas_strength = defaults.m_rcas_strength;
    m_click_by_tap = defaults.m_click_by_tap;
    m_decoder_threads = defaults.m_decoder_threads;
    m_frames_queue_size = defaults.m_frames_queue_size;
    m_sops = defaults.m_sops;
    m_play_audio = defaults.m_play_audio;
    m_write_log = defaults.m_write_log;
    m_swap_ui_keys = defaults.m_swap_ui_keys;
    m_swap_joycon_stick_to_dpad = defaults.m_swap_joycon_stick_to_dpad;
    m_touchscreen_mouse_mode = defaults.m_touchscreen_mouse_mode;
    m_swap_mouse_keys = defaults.m_swap_mouse_keys;
    m_swap_mouse_scroll = defaults.m_swap_mouse_scroll;
    m_rumble_force = defaults.m_rumble_force;
    m_volume = defaults.m_volume;
    m_use_hw_decoding = defaults.m_use_hw_decoding;
    m_keyboard_type = defaults.m_keyboard_type;
    m_overlay_system_button = defaults.m_overlay_system_button;
    m_guide_system_button = defaults.m_guide_system_button;
    m_keyboard_fingers = defaults.m_keyboard_fingers;
    m_keyboard_locale = defaults.m_keyboard_locale;
    m_volume_amplification = defaults.m_volume_amplification;
    m_current_mapping_layout = defaults.m_current_mapping_layout;
    m_guide_key_options = defaults.m_guide_key_options;
    m_overlay_options = defaults.m_overlay_options;
    m_mouse_input_options = defaults.m_mouse_input_options;
    m_deadzone_stick_left = defaults.m_deadzone_stick_left;
    m_deadzone_stick_right = defaults.m_deadzone_stick_right;
    m_disconnect_options = defaults.m_disconnect_options;
    m_stream_stats_mode = defaults.m_stream_stats_mode;
    m_power_profile = defaults.m_power_profile;

    set_mouse_speed_multiplier(defaults.m_mouse_speed_multiplier);
    set_mouse_scroll_multiplier(defaults.m_mouse_scroll_multiplier);
#ifdef __SWITCH__
    set_halfcon_mapping(brls::HalfJoyConSide::LEFT, defaults.m_halfcon_mappings[0]);
    set_halfcon_mapping(brls::HalfJoyConSide::RIGHT, defaults.m_halfcon_mappings[1]);
#endif
    save();
}

#ifdef __SWITCH__
const brls::HalfJoyConMapping& Settings::get_halfcon_mapping(brls::HalfJoyConSide side) const
{
    return m_halfcon_mappings[side == brls::HalfJoyConSide::LEFT ? 0 : 1];
}

void Settings::set_halfcon_mapping(brls::HalfJoyConSide side, const brls::HalfJoyConMapping& mapping)
{
    if (side == brls::HalfJoyConSide::NONE)
        return;
    auto& target = m_halfcon_mappings[side == brls::HalfJoyConSide::LEFT ? 0 : 1];
    for (size_t i = 0; i < target.size(); ++i)
        target[i] = brls::validHalfJoyConAction(mapping[i]) ? mapping[i] : brls::HALF_JOYCON_UNMAPPED;
    static_cast<brls::SwitchInputManager*>(Application::getPlatform()->getInputManager())
        ->setHalfJoyConMapping(side, target);
}
#endif

void Settings::save()
{
    json_t* root = json_object();

    if (root)
    {
#ifdef __SWITCH__
        json_t* half = json_object();
        json_object_set_new(half, "version", json_integer(1));
        const char* names[] = { "left", "right" };
        for (size_t side = 0; side < m_halfcon_mappings.size(); ++side)
        {
            json_t* bindings = json_array();
            for (int action : m_halfcon_mappings[side])
                json_array_append_new(bindings, json_integer(action));
            json_object_set_new(half, names[side], bindings);
        }
        json_object_set_new(root, "halfcon_mapping", half);
#endif
        if (json_t* hosts = json_array())
        {
            for (const auto& host : m_hosts)
            {
                if (json_t* json = json_object())
                {
                    json_object_set_new(json, "address", json_string(host.address.c_str()));
                    json_object_set_new(json, "remote_address", json_string(host.remoteAddress.c_str()));
                    json_object_set_new(json, "hostname", json_string(host.hostname.c_str()));
                    json_object_set_new(json, "mac", json_string(host.mac.c_str()));
                    if (!host.serverCert.empty())
                        json_object_set_new(json, "server_cert", json_string(host.serverCert.c_str()));
                    if (json_t* apps = json_array())
                    {
                        for (auto app : host.favorites)
                        {
                            if (json_t* jsonApp = json_object())
                            {
                                json_object_set_new(jsonApp, "name", json_string(app.name.c_str()));
                                json_object_set_new(jsonApp, "id", json_integer(app.app_id));
                                json_array_append_new(apps, jsonApp);
                            }
                        }
                        json_object_set_new(json, "favorites", apps);
                    }
                    json_array_append_new(hosts, json);
                }
            }
            json_object_set_new(root, "hosts", hosts);
        }

        if (json_t* settings = json_object()) {
            json_object_set_new(settings, "resolution", json_integer(m_resolution));
            json_object_set_new(settings, "native_resolution_scale", json_integer(m_native_resolution_scale));
            json_object_set_new(settings, "fps", json_integer(m_fps));
#ifdef __SWITCH2__
            json_object_set_new(settings, "fps_before_2160p", json_integer(m_fps_before_2160p));
#endif
            json_object_set_new(settings, "video_codec", json_integer(m_video_codec));
            json_object_set_new(settings, "audio_backend", json_integer(m_audio_backend));
            json_object_set_new(settings, "bitrate", json_integer(m_bitrate));
            json_object_set_new(settings, "decoder_threads", json_integer(m_decoder_threads));
            json_object_set_new(settings, "frames_queue_size", json_integer(m_frames_queue_size));
            json_object_set_new(settings, "enable_hdr", m_enable_hdr ? json_true() : json_false());
            json_object_set_new(settings, "enable_upscaling", upscaling() ? json_true() : json_false());
            json_object_set_new(settings, "upscaling_mode", json_integer(upscaling_mode()));
            json_object_set_new(settings, "enable_dithering", m_enable_dithering ? json_true() : json_false());
            json_object_set_new(settings, "dithering_strength", json_integer(m_dithering_strength));
            json_object_set_new(settings, "enable_rcas", m_enable_rcas ? json_true() : json_false());
            json_object_set_new(settings, "rcas_strength", json_integer(m_rcas_strength));
            json_object_set_new(settings, "click_by_tap", m_click_by_tap ? json_true() : json_false());
            json_object_set_new(settings, "use_hw_decoding", m_use_hw_decoding ? json_true() : json_false());
            json_object_set_new(settings, "sops", m_sops ? json_true() : json_false());
            json_object_set_new(settings, "play_audio", m_play_audio ? json_true() : json_false());
            json_object_set_new(settings, "write_log", m_write_log ? json_true() : json_false());
            json_object_set_new(settings, "stream_stats", json_integer((int)m_stream_stats_mode));
            json_object_set_new(settings, "power_profile", json_integer((int)m_power_profile));
            json_object_set_new(settings, "swap_ui_keys", m_swap_ui_keys ? json_true() : json_false());
            json_object_set_new(settings, "swap_joycon_stick_to_dpad", m_swap_joycon_stick_to_dpad ? json_true() : json_false());
            json_object_set_new(settings, "touchscreen_mouse_mode", m_touchscreen_mouse_mode ? json_true() : json_false());
            json_object_set_new(settings, "swap_mouse_keys", m_swap_mouse_keys ? json_true() : json_false());
            json_object_set_new(settings, "swap_mouse_scroll", m_swap_mouse_scroll ? json_true() : json_false());
            json_object_set_new(settings, "volume_amplification", m_volume_amplification ? json_true() : json_false());
            json_object_set_new(settings, "stream_volume", json_integer(m_volume));
            json_object_set_new(settings, "overlay_hold_time", json_integer(m_overlay_options.holdTime));
            json_object_set_new(settings, "mouse_input_hold_time", json_integer(m_mouse_input_options.holdTime));
            json_object_set_new(settings, "disconnect_hold_time", json_integer(m_disconnect_options.holdTime));
            json_object_set_new(settings, "mouse_speed_multiplier", json_integer(m_mouse_speed_multiplier));
            json_object_set_new(settings, "mouse_scroll_multiplier", json_integer(m_mouse_scroll_multiplier));
            json_object_set_new(settings, "deadzone_stick_left", json_integer(int(m_deadzone_stick_left * 100.f)));
            json_object_set_new(settings, "deadzone_stick_right", json_integer(int(m_deadzone_stick_right * 100.f)));
            json_object_set_new(settings, "rumble_force", json_integer(m_rumble_force));
            json_object_set_new(settings, "current_mapping_layout", json_integer(m_current_mapping_layout));
            json_object_set_new(settings, "keyboard_type", json_integer(m_keyboard_type));
            json_object_set_new(settings, "keyboard_fingers", json_integer(m_keyboard_fingers));
            json_object_set_new(settings, "overlay_system_button", json_integer((int)m_overlay_system_button));
            json_object_set_new(settings, "guide_system_button", json_integer((int)m_guide_system_button));

            if (json_t* overlayButtons = json_array()) {
                for (auto button: m_overlay_options.buttons) {
                    json_array_append_new(overlayButtons, json_integer(button));
                }
                json_object_set_new(settings, "overlay_buttons", overlayButtons);
            }

            if (json_t* mouseInputButtons = json_array()) {
                for (auto button: m_mouse_input_options.buttons) {
                    json_array_append_new(mouseInputButtons, json_integer(button));
                }
                json_object_set_new(settings, "mouse_input_buttons", mouseInputButtons);
            }

            if (json_t* disconnectButtons = json_array()) {
                for (auto button: m_disconnect_options.buttons) {
                    json_array_append_new(disconnectButtons, json_integer(button));
                }
                json_object_set_new(settings, "disconnect_buttons", disconnectButtons);
            }
            
            if (json_t* guideKeyButtons = json_array()) { 
                for (auto button: m_guide_key_options.buttons) {
                    json_array_append_new(guideKeyButtons, json_integer(button));
                }
                json_object_set_new(settings, "guide_key_buttons", guideKeyButtons);
            }
            
            json_object_set_new(root, "settings", settings);
        }

        if (json_t* hosts = json_array()) {
            for (const auto& mappint_layout: m_mapping_laouts) {
                if (!mappint_layout.editable) continue;
                
                if (json_t* json = json_object()) {
                    json_object_set_new(json, "title", json_string(mappint_layout.title.c_str()));
                    if (json_t* mapping = json_object()) {
                        for (auto key: mappint_layout.mapping) {
                            json_object_set_new(mapping, std::to_string(key.first).c_str(), json_string(std::to_string(key.second).c_str()));
                        }
                        json_object_set_new(json, "mapping", mapping);
                    }
                    json_array_append_new(hosts, json);
                }
            }
            json_object_set_new(root, "mapping_layouts", hosts);
        }
        
        json_dump_file(root, settings_file_path(m_working_dir).c_str(), JSON_INDENT(4));
        json_decref(root);
    }
}

void Settings::loadBaseLayouts() {
    KeyMappingLayout defaultLayout {
        .title = "settings/keys_mapping_default"_i18n,
        .editable = false,
        .mapping = {}
    };
    KeyMappingLayout swapLayout {
        .title = "settings/keys_mapping_swap"_i18n,
        .editable = false,
        .mapping = { {ControllerButton::BUTTON_A, ControllerButton::BUTTON_B}, {ControllerButton::BUTTON_B, ControllerButton::BUTTON_A}, {ControllerButton::BUTTON_X, ControllerButton::BUTTON_Y}, {ControllerButton::BUTTON_Y, ControllerButton::BUTTON_X} }
    };

    m_mapping_laouts.push_back(defaultLayout);
    m_mapping_laouts.push_back(swapLayout);
}

int Settings::get_current_mapping_layout() {
    if (m_current_mapping_layout >= m_mapping_laouts.size())
        return 0;
    return m_current_mapping_layout;
}
