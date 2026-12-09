//
//  settings_tab.cpp
//  Moonlight
//
//  Created by XITRIX on 26.05.2021.
//

#ifdef PLATFORM_SWITCH
#include <borealis/platforms/switch/switch_input.hpp>
#endif

#ifdef __SWITCH2__
#include <switch.h>
#endif

#include "settings_tab.hpp"
#include "Settings.hpp"
#include "MouseScrollSettings.hpp"
#include "SystemButtonSettings.hpp"
#include "helper.hpp"
#include "main_tabs_view.hpp"
#include "button_selecting_dialog.hpp"
#include "mapping_layout_editor.hpp"
#include "halfcon_mapping_view.hpp"
#include "UpscalingSupport.hpp"
#ifdef __SWITCH2__
#include "Switch2VideoDecoder.hpp"
#endif
#include <cmath>
#include <iomanip>
#include <sstream>

#define SET_SETTING(n, func)                                                   \
    case n:                                                                    \
        Settings::instance().func;                                             \
        break;

#define GET_SETTINGS(combo_box, n, i)                                          \
    case n:                                                                    \
        combo_box->setSelection(i);                                            \
        break;

#define DEFAULT                                                                \
    default:                                                                   \
        break;

using namespace brls::literals;

namespace {
void updateStrengthControl(BooleanSliderCell* cell,
                           bool enabled, const std::string& detailText) {
    cell->setSliderVisibility(enabled ? brls::Visibility::VISIBLE
                                      : brls::Visibility::GONE);
    cell->setValueText(enabled ? detailText : "");
}

float sliderProgressToDitheringStrength(float progress) {
    return static_cast<float>(int(progress * 9.0f + 0.5f) + 1);
}

float ditheringStrengthToSliderProgress(float strength) {
    if (strength < 1.0f)
        strength = 1.0f;
    else if (strength > 10.0f)
        strength = 10.0f;

    return (strength - 1.0f) / 9.0f;
}

std::string getDitheringStrengthText(float strength) {
    return std::to_string(int(strength));
}

std::string getRcasStrengthText(float strength) {
    return std::to_string(int(strength * 100.0f)) + "%";
}

#ifdef __SWITCH2__
int codecFormats(VideoCodec codec) {
    switch (codec) {
    case H265:
        return VIDEO_FORMAT_MASK_H265;
    case AV1:
        return VIDEO_FORMAT_MASK_AV1;
    default:
        return VIDEO_FORMAT_MASK_H264;
    }
}

// The console's own screen runs at 120 Hz. A TV reports what it switched to
// after the 120 Hz request made for 120 FPS streams up to 1440p.
bool displayRunsAt120Hz() {
    if (appletGetOperationMode() == AppletOperationMode_Handheld)
        return true;

    Vi2Display* display = nullptr;
    u32 hz = 0;
    bool vrr = false;
    if (R_FAILED(nwindowGetVi2Display(nwindowGetDefault(), &display)) || !display ||
        R_FAILED(vi2QueryDisplayRefreshRate(display, &hz, &vrr)))
        return true;
    return hz == 120;
}
#endif
}

#if defined(__SWITCH__)
std::vector<std::string> audio_backends {
    "Audren",
};
#elif defined(__SDL2__) || defined(__SDL3__)
std::vector<std::string> audio_backends {
#if defined(__SDL3__)
    "SDL3",
#else
    "SDL2",
#endif
};
#else
std::vector<std::string> audio_backends;
#endif


SettingsTab::SettingsTab() {
    // Inflate the tab from the XML file
    this->inflateFromXMLRes("xml/tabs/settings.xml");

    registerAction("settings/reset_defaults"_i18n, BUTTON_Y, [](View*) {
        confirmReset();
        return true;
    });

    std::vector<std::string> resolutions = {
        "settings/resolution_native"_i18n,
        "360p",
        "480p",
        "540p",
        "720p",
        "1080p",
#if !defined(__PSV__)
        "1440p",
#endif
#ifdef __SWITCH2__
        "2160p (4K)",
#endif
    };
    resolution->setText("settings/resolution"_i18n);
    resolution->setData(resolutions);
    switch (Settings::instance().resolution()) {
        GET_SETTINGS(resolution, -1, 0);
        GET_SETTINGS(resolution, 360, 1);
        GET_SETTINGS(resolution, 480, 2);
        GET_SETTINGS(resolution, 540, 3);
        GET_SETTINGS(resolution, 720, 4);
        GET_SETTINGS(resolution, 1080, 5);
#if !defined(__PSV__)
        GET_SETTINGS(resolution, 1440, 6);
#endif
#ifdef __SWITCH2__
        GET_SETTINGS(resolution, 2160, 7);
#endif
        DEFAULT;
    }

#ifdef __SWITCH2__
    // 1440p and 2160p, the last two entries, are only offered when docked.
    // A saved docked size is kept and streams 1080p in handheld mode.
    if (appletGetOperationMode() == AppletOperationMode_Handheld) {
        const int dockedOnly = 6;
        const int saved = Settings::instance().resolution();
        if (saved == 1440 || saved == 2160) {
            const std::string savedName = resolutions[saved == 1440 ? 6 : 7];
            resolution->setSelection(dockedOnly - 1, true);
            resolution->setDetailText(brls::getStr("settings/resolution_when_docked",
                                                   resolutions[dockedOnly - 1], savedName));
        }
        resolutions.resize(dockedOnly);
        resolution->setData(resolutions);
        resolutionHint->setVisibility(brls::Visibility::VISIBLE);
    }
#endif

    std::vector<std::string> nativeResolutionScales = {
        "0.5x", "0.75x", "1.0x",
#if !defined(__PSV__)
        "2.0x",
#endif
    };
    resolutionScale->setText("settings/resolution_scale"_i18n);
    resolutionScale->setData(nativeResolutionScales);
    switch (Settings::instance().native_resolution_scale()) {
        GET_SETTINGS(resolutionScale, 50, 0);
        GET_SETTINGS(resolutionScale, 75, 1);
        GET_SETTINGS(resolutionScale, 100, 2);
#if !defined(__PSV__)
        GET_SETTINGS(resolutionScale, 200, 3);
#endif
        default:
            resolutionScale->setSelection(2);
            break;
    }
    resolutionScale->getEvent()->subscribe([](int selected) {
        switch (selected) {
            SET_SETTING(0, set_native_resolution_scale(50));
            SET_SETTING(1, set_native_resolution_scale(75));
            SET_SETTING(2, set_native_resolution_scale(100));
#if !defined(__PSV__)
            SET_SETTING(3, set_native_resolution_scale(200));
#endif
            DEFAULT;
        }
    });

#ifdef SUPPORT_UPSCALING
    if (!isVideoUpscalingSupported()) {
        imageAdjustmentsHeader->removeFromSuperView(true);
        dithering->removeFromSuperView(true);
        upscaling->removeFromSuperView(true);
        upscalingMode->removeFromSuperView(true);
        rcas->removeFromSuperView(true);
    } else {
        auto updateDitheringControls = [this](bool enabled) {
            updateStrengthControl(dithering, enabled,
                                  getDitheringStrengthText(
                                      Settings::instance().dithering_strength()));
        };
        auto updateRcasControls = [this](bool enabled) {
            updateStrengthControl(rcas, enabled,
                                  getRcasStrengthText(
                                      Settings::instance().rcas_strength()));
        };

        dithering->init("settings/dithering"_i18n, Settings::instance().dithering(),
                        [updateDitheringControls](bool value) {
                            Settings::instance().set_dithering(value);
                            updateDitheringControls(value);
                        });
        const float ditheringStrength = Settings::instance().dithering_strength();
        dithering->getProgressEvent()->subscribe([this](float value) {
            const float strength = sliderProgressToDitheringStrength(value);
            Settings::instance().set_dithering_strength(strength);
            updateStrengthControl(dithering,
                                  Settings::instance().dithering(),
                                  getDitheringStrengthText(strength));
        });
        dithering->setProgress(
            ditheringStrengthToSliderProgress(ditheringStrength));
        updateDitheringControls(Settings::instance().dithering());

#if defined(PLATFORM_APPLE) && !defined(PLATFORM_TVOS)
        upscaling->removeFromSuperView(true);
        upscalingMode->init(
            "settings/upscaling"_i18n,
            {"hints/off"_i18n, "MetalFX", "FSR1"},
            (int)Settings::instance().upscaling_mode(),
            [](int value) { Settings::instance().set_upscaling_mode((UpscalingMode)value); });
#else
        upscalingMode->removeFromSuperView(true);
        upscaling->init("settings/upscaling"_i18n, Settings::instance().upscaling(),
                        [](bool value) { Settings::instance().set_upscaling(value); });
#endif
        rcas->init("settings/rcas_sharpening"_i18n, Settings::instance().rcas(),
                   [updateRcasControls](bool value) {
                       Settings::instance().set_rcas(value);
                       updateRcasControls(value);
                   });

        const float rcasStrength = Settings::instance().rcas_strength();
        rcas->getProgressEvent()->subscribe([this](float value) {
            Settings::instance().set_rcas_strength(value);
            updateStrengthControl(rcas,
                                  Settings::instance().rcas(),
                                  getRcasStrengthText(value));
        });
        rcas->setProgress(rcasStrength);
        updateRcasControls(Settings::instance().rcas());
    }
#else
    imageAdjustmentsHeader->removeFromSuperView(true);
    dithering->removeFromSuperView(true);
    upscaling->removeFromSuperView(true);
    upscalingMode->removeFromSuperView(true);
    rcas->removeFromSuperView(true);
#endif

    auto updateNativeResolutionScaleVisibility = [this]() {
        resolutionScale->setVisibility(
            resolution->getSelection() == 0 ? brls::Visibility::VISIBLE
                                            : brls::Visibility::GONE);
    };
    updateNativeResolutionScaleVisibility();

    resolution->getEvent()->subscribe([this, updateNativeResolutionScaleVisibility](int selected) {
        switch (selected) {
            SET_SETTING(0, set_resolution(-1));
            SET_SETTING(1, set_resolution(360));
            SET_SETTING(2, set_resolution(480));
            SET_SETTING(3, set_resolution(540));
            SET_SETTING(4, set_resolution(720));
            SET_SETTING(5, set_resolution(1080));
#if !defined(__PSV__)
            SET_SETTING(6, set_resolution(1440));
#endif
#ifdef __SWITCH2__
            SET_SETTING(7, set_resolution(2160));
#endif
            DEFAULT;
        }
        updateNativeResolutionScaleVisibility();
    });

#if defined(__PSV__)
    std::vector<std::string> fpss = {
        "24",
        "30",
        "40",
        "50",
        "60",
    };
#else
    std::vector<std::string> fpss = {
        "30",
        "40",
        "60",
        "120",
    };
#endif
    fps->setText("settings/fps"_i18n);
    fps->setData(fpss);
    switch (Settings::instance().fps()) {
#if defined(__PSV__)
        GET_SETTINGS(fps, 24, 0);
        GET_SETTINGS(fps, 30, 1);
        GET_SETTINGS(fps, 40, 2);
        GET_SETTINGS(fps, 50, 3);
        GET_SETTINGS(fps, 60, 4);
#else
        GET_SETTINGS(fps, 30, 0);
        GET_SETTINGS(fps, 40, 1);
        GET_SETTINGS(fps, 60, 2);
        GET_SETTINGS(fps, 120, 3);
#endif
        DEFAULT;
    }
    fps->getEvent()->subscribe([](int selected) {
        switch (selected) {
#if defined(__PSV__)
            SET_SETTING(0, set_fps(24));
            SET_SETTING(1, set_fps(30));
            SET_SETTING(2, set_fps(40));
            SET_SETTING(3, set_fps(50));
            SET_SETTING(4, set_fps(60));
#else
            SET_SETTING(0, set_fps(30));
            SET_SETTING(1, set_fps(40));
            SET_SETTING(2, set_fps(60));
            SET_SETTING(3, set_fps(120));
#endif
            DEFAULT;
        }
    });

#ifdef __SWITCH2__
    // 2160p streams at 60 FPS. The previous rate comes back at a smaller size.
    auto limitFpsAt2160p = [this, fpss]() {
        auto& settings = Settings::instance();
        const bool at2160p = settings.resolution() == 2160;
        if (at2160p && settings.fps() != 60) {
            settings.set_fps_before_2160p(settings.fps());
            settings.set_fps(60);
        } else if (!at2160p && settings.fps_before_2160p() > 0) {
            settings.set_fps(settings.fps_before_2160p());
            settings.set_fps_before_2160p(0);
        }

        auto it = std::find(fpss.begin(), fpss.end(),
                            std::to_string(settings.fps()));
        if (it != fpss.end())
            fps->setSelection(int(it - fpss.begin()), true);

        auto theme = brls::Application::getTheme();
        fps->setFocusable(!at2160p);
        fps->title->setTextColor(
            theme[at2160p ? "brls/text_disabled" : "brls/text"]);
        updateFpsHint();
    };
    limitFpsAt2160p();
    resolution->getEvent()->subscribe(
        [limitFpsAt2160p](int) { limitFpsAt2160p(); });
    fps->getEvent()->subscribe([this](int) { updateFpsHint(); });
#endif

    std::vector<std::string> decoders = {"settings/zero_threads"_i18n, "2", "3",
                                         "4"};
    decoder->setText("settings/decoder_threads"_i18n);
    decoder->setData(decoders);
    switch (Settings::instance().decoder_threads()) {
        GET_SETTINGS(decoder, 0, 0);
        GET_SETTINGS(decoder, 2, 1);
        GET_SETTINGS(decoder, 3, 2);
        GET_SETTINGS(decoder, 4, 3);
        DEFAULT;
    }
    decoder->getEvent()->subscribe([](int selected) {
        switch (selected) {
            SET_SETTING(0, set_decoder_threads(0));
            SET_SETTING(1, set_decoder_threads(2));
            SET_SETTING(2, set_decoder_threads(3));
            SET_SETTING(3, set_decoder_threads(4));
            DEFAULT;
        }
    });

#ifdef __SWITCH2__
    // Offer the codecs the decoder takes, in hardware or through FFmpeg.
    std::vector<VideoCodec> supportedCodecs;
    for (VideoCodec candidate : {H264, H265, AV1}) {
        if (codecFormats(candidate) & (Switch2VideoDecoder::hardwareFormats() |
                                       Switch2VideoDecoder::softwareFormats()))
            supportedCodecs.push_back(candidate);
    }
#else
    std::vector<VideoCodec> supportedCodecs = {
        H264,
#if !defined(__PSV__)
        H265,
#endif
    };
#endif

    std::vector<std::string> supportedCodecNames;
    for (int i = 0; i < supportedCodecs.size(); i++) {
        std::string name = getVideoCodecName(supportedCodecs[i]);
#ifdef __SWITCH2__
        if (!(codecFormats(supportedCodecs[i]) & Switch2VideoDecoder::hardwareFormats()))
            name += " (software)";
#endif
        supportedCodecNames.push_back(name);
    }

    auto it = find(supportedCodecs.begin(), supportedCodecs.end(), Settings::instance().video_codec());

    int selected = 0;
    if (it != supportedCodecs.end()) {
        int index = it - supportedCodecs.begin();
        selected = index;
    }

    codec->init("settings/video_codec"_i18n, supportedCodecNames, selected,
        [this, supportedCodecs](int selected)
        {
            Settings::instance().set_video_codec(supportedCodecs[selected]);
#ifdef __SWITCH2__
            updateHwDecoding(supportedCodecs[selected]);
#endif
        });

    requestHdr->init("settings/request_hdr"_i18n, Settings::instance().request_hdr(),
                     [](bool value) { Settings::instance().set_request_hdr(value); });

 #ifndef SUPPORT_HDR
    requestHdr->removeFromSuperView(true);
 #endif

    hwDecoding->init("settings/use_hw_decoding"_i18n, Settings::instance().use_hw_decoding(),
        [](bool value) { Settings::instance().set_use_hw_decoding(value); });

#if defined(__SWITCH2__)
    updateHwDecoding(supportedCodecs[selected]);
#elif defined(__linux__) && defined(PLATFORM_DESKTOP)
    hwDecoding->setEnabled(true);
#else
    hwDecoding->setEnabled(false);
#endif

#ifdef __SWITCH2__
    powerProfile->init("settings/power"_i18n,
                       {"settings/power_auto"_i18n, "settings/power_battery_saver"_i18n,
                        "settings/power_performance"_i18n},
                       (int)Settings::instance().power_profile(),
                       [](int selected) {
                           Settings::instance().set_power_profile((PowerProfile)selected);
                       });
#else
    powerProfile->removeFromSuperView(true);
#endif

#if defined(__PSV__)
    const float mbpsMaxLimit = 20000;
#elif defined(PLATFORM_SWITCH)
    const float mbpsMaxLimit = 100000;
#else
    const float mbpsMaxLimit = 150000;
#endif

    const float limitOffset = 500;
    const float limit = mbpsMaxLimit - limitOffset;

    float progress = (Settings::instance().bitrate() - limitOffset) / limit;
    slider->getProgressEvent()->subscribe([this, limitOffset, limit](float progress) {
        int bitrate = progress * limit + limitOffset;
        float fbitrate = bitrate / 1000.0f;
        std::stringstream stream;
        stream << std::fixed << std::setprecision(1) << fbitrate;
        header->setSubtitle(stream.str() + " Mbps");
        Settings::instance().set_bitrate(bitrate);
    });
    slider->setProgress(progress);

#if defined(__SWITCH__)
    audioBackend->init("settings/audio_backend"_i18n, audio_backends, 0,
                       [](int) { Settings::instance().set_audio_backend(AUDREN); });
#elif defined(__SDL2__) || defined(__SDL3__)
    audioBackend->init("settings/audio_backend"_i18n, audio_backends, Settings::instance().audio_backend(),
                       [](int selected) { Settings::instance().set_audio_backend((AudioBackend)selected); });
#else
    audioBackend->removeFromSuperView(true);
#endif

    optimal->init("settings/usops"_i18n, Settings::instance().sops(),
                  [](bool value) { Settings::instance().set_sops(value); });

    pcAudio->init(
        "settings/paop"_i18n, Settings::instance().play_audio(),
        [](bool value) { Settings::instance().set_play_audio(value); });

    swapUi->init("settings/swap_ui"_i18n, Settings::instance().swap_ui_keys(),
                 [](bool value) {
                     Settings::instance().set_swap_ui_keys(value);
                     brls::async([value] {
                         brls::sync([value] {
                             brls::Application::setSwapInputKeys(value);
                         });
                     });
                 });

    std::vector<std::string> layouts;
    for (KeyMappingLayout layout : *Settings::instance().get_mapping_laouts())
        layouts.push_back(layout.title);
    layouts.push_back("settings/keys_mapping_create_new"_i18n);

    swapGame->setText("settings/keys_mapping_title"_i18n);
#ifdef __SWITCH__
    halfconMapping->setText("halfcon/title"_i18n);
    halfconMapping->registerClickAction(
        [this](View*)
        {
            this->present(new HalfConMappingView());
            return true;
        });
#else
    halfconMapping->setVisibility(Visibility::GONE);
#endif
    swapGame->setDetailTextColor(Application::getTheme()["brls/list/listItem_value_color"]);
    swapGame->setDetailText(layouts[Settings::instance().get_current_mapping_layout()]);

    swapGame->registerClickAction([this](View* view) {
        auto layouts = *Settings::instance().get_mapping_laouts();
        int current = Settings::instance().get_current_mapping_layout();

        std::vector<std::string> layoutTexts;
        for (KeyMappingLayout layout : layouts)
            layoutTexts.push_back(layout.title);
        layoutTexts.push_back("settings/keys_mapping_create_new"_i18n);

        Dropdown* dropdown = new Dropdown(
            swapGame->title->getFullText(), layoutTexts,
            [this, layoutTexts](int selected) {
                if (selected <
                    Settings::instance().get_mapping_laouts()->size()) {
                    Settings::instance().set_current_mapping_layout(selected);
                    swapGame->setDetailText(layoutTexts[selected]);
                }
            },
            Settings::instance().get_current_mapping_layout(),
            [this](int selected) {
                if (Settings::instance().get_mapping_laouts()->size() ==
                    selected) {
                    KeyMappingLayout layout;
                    layout.title = "settings/keys_mapping_new_title"_i18n;
                    layout.editable = true;
                    Settings::instance().get_mapping_laouts()->push_back(
                        layout);
                    Settings::instance().set_current_mapping_layout(selected);
                    swapGame->setDetailText(layout.title);

                    // Show layout editor View
                    MappingLayoutEditor* editor =
                        new MappingLayoutEditor(selected, [this] {
                            auto currentLayout =
                                Settings::instance().get_mapping_laouts()->at(
                                    Settings::instance()
                                        .get_current_mapping_layout());
                            this->swapGame->setDetailText(currentLayout.title);
                        });
                    this->present(editor);
                }
            });

        dropdown->registerAction(
            "common/edit"_i18n, BUTTON_Y, [this, dropdown](View* view) {
                Application::popActivity(
                    brls::TransitionAnimation::FADE, [this, dropdown]() {
                        RecyclerCell* cell = dynamic_cast<RecyclerCell*>(
                            dropdown->getDefaultFocus());
                        if (cell) {
                            // Show layout editor View
                            int index = cell->getIndexPath().row;
                            MappingLayoutEditor* editor =
                                new MappingLayoutEditor(index, [this] {
                                    auto currentLayout =
                                        Settings::instance()
                                            .get_mapping_laouts()
                                            ->at(
                                                Settings::instance()
                                                    .get_current_mapping_layout());
                                    this->swapGame->setDetailText(
                                        currentLayout.title);
                                });
                            this->present(editor);
                        }
                    });
                return true;
            });
        dropdown->setActionAvailable(BUTTON_Y, current < layouts.size() &&
                                                   layouts[current].editable);

        dropdown->getCellFocusDidChangeEvent()->subscribe(
            [dropdown](RecyclerCell* cell) {
                auto layouts = Settings::instance().get_mapping_laouts();
                int index = cell->getIndexPath().row;
                int layoutsCount =
                    (int)Settings::instance().get_mapping_laouts()->size();
                dropdown->setActionAvailable(BUTTON_Y,
                                             index < layoutsCount &&
                                                 layouts->at(index).editable);
            });

        Application::pushActivity(new Activity(dropdown));
        return true;
    });


    deadzoneStickLeft->setText("settings/deadzone/stick_left"_i18n);
    deadzoneStickRight->setText("settings/deadzone/stick_right"_i18n);

    updateDeadZoneItems();

    deadzoneStickLeft->registerClickAction([this](View* view) {
        int currentValue = int(Settings::instance().get_deadzone_stick_left() * 100);
        bool res = Application::getImeManager()->openForNumber([&](long number) {
                                                        Settings::instance().set_deadzone_stick_left(float(number) / 100.f);
                                                        this->updateDeadZoneItems();
                                                    },
                                                    "settings/deadzone/stick_left"_i18n, "settings/deadzone/input_hint"_i18n, 2,
                                                    currentValue > 0 ? std::to_string(currentValue) : "", "",
                                                    "", 0);

        if (!res) {
            Settings::instance().set_deadzone_stick_left(0);
            this->updateDeadZoneItems();
        }

        return true;
    });

    deadzoneStickRight->registerClickAction([this](View* view) {
        int currentValue = int(Settings::instance().get_deadzone_stick_right() * 100);
        bool res = Application::getImeManager()->openForNumber([&](long number) {
                                                        Settings::instance().set_deadzone_stick_right(float(number) / 100.f);
                                                        this->updateDeadZoneItems();
                                                    },
                                                    "settings/deadzone/stick_right"_i18n, "settings/deadzone/input_hint"_i18n, 2,
                                                    currentValue > 0 ? std::to_string(currentValue) : "", "",
                                                    "", 0);

        if (!res) {
            Settings::instance().set_deadzone_stick_right(0);
            this->updateDeadZoneItems();
        }

        return true;
    });

    float rumbleForceProgress = Settings::instance().get_rumble_force();
    rumbleForceSlider->getProgressEvent()->subscribe([this](float value) {
        std::stringstream stream;
        stream << std::fixed << std::setprecision(1) << int(value * 100);
        rumbleForceHeader->setSubtitle(stream.str() + "%");
        Settings::instance().set_rumble_force(value);
    });
    rumbleForceSlider->setProgress(rumbleForceProgress);

    swapStickToDpad->init("settings/swap_stick_to_dpad"_i18n, Settings::instance().swap_joycon_stick_to_dpad(),
                          [](bool value) { Settings::instance().set_swap_joycon_stick_to_dpad(value); });

    guideKeyButtons->setText("settings/guide_key_buttons"_i18n);
    setupButtonsSelectorCell(guideKeyButtons,
                             Settings::instance().guide_key_options().buttons);
    guideKeyButtons->registerClickAction([this](View* view) {
        ButtonSelectingDialog* dialog = ButtonSelectingDialog::create(
            "settings/guide_key_setup_message"_i18n, [this](auto buttons) {
                auto options = Settings::instance().guide_key_options();
                options.buttons = buttons;
                Settings::instance().set_guide_key_options(options);
                setupButtonsSelectorCell(guideKeyButtons, buttons);
            });

        dialog->open();
        return true;
    });

#ifndef PLATFORM_SWITCH
    guideBySystemButton->removeFromSuperView();
    overlayBySystemButton->removeFromSuperView();
#else
    guideBySystemButton->init(
        "settings/use_system_button"_i18n,
        systemButtonOptions(),
        (int) Settings::instance().get_guide_system_button(), [this](int value) {
            if (value != 0 && Settings::instance().get_overlay_system_button() == (ButtonOverrideType) value) {
                brls::sync([this, value](){
                    showError("settings/system_button_duplication_error"_i18n, [](){});
                });
                guideBySystemButton->setSelection((int) Settings::instance().get_guide_system_button(), true);
                return;
            }

            Settings::instance().set_guide_system_button((ButtonOverrideType) value);

            auto color = Settings::instance().get_guide_system_button() == ButtonOverrideType::NONE ?
                Application::getTheme()["brls/text_disabled"] : Application::getTheme()["brls/accent"];
            guideBySystemButton->setDetailTextColor(color);
        });
    auto color = Settings::instance().get_guide_system_button() == ButtonOverrideType::NONE ?
         Application::getTheme()["brls/text_disabled"] : Application::getTheme()["brls/accent"];
    guideBySystemButton->setDetailTextColor(color);

    overlayBySystemButton->init(
        "settings/use_system_button"_i18n,
        systemButtonOptions(),
        (int) Settings::instance().get_overlay_system_button(), [this](int value) {
            if (value != 0 && Settings::instance().get_guide_system_button() == (ButtonOverrideType) value) {
                brls::sync([this, value](){
                    showError("settings/system_button_duplication_error"_i18n, [](){});
                });
                overlayBySystemButton->setSelection((int) Settings::instance().get_overlay_system_button(), true);
                return;
            }

            Settings::instance().set_overlay_system_button((ButtonOverrideType) value);

            auto color = Settings::instance().get_overlay_system_button() == ButtonOverrideType::NONE ?
                Application::getTheme()["brls/text_disabled"] : Application::getTheme()["brls/accent"];
            overlayBySystemButton->setDetailTextColor(color);
        });
    color = Settings::instance().get_overlay_system_button() == ButtonOverrideType::NONE ?
         Application::getTheme()["brls/text_disabled"] : Application::getTheme()["brls/accent"];
    overlayBySystemButton->setDetailTextColor(color);
#endif

    overlayTime->init(
        "settings/overlay_time"_i18n,
        {"settings/overlay_zero_time"_i18n, "1", "2", "3", "4", "5"},
        Settings::instance().overlay_options().holdTime, [](int value) {
            auto options = Settings::instance().overlay_options();
            options.holdTime = value;
            Settings::instance().set_overlay_options(options);
        });

    overlayButtons->setText("settings/overlay_buttons"_i18n);
    setupButtonsSelectorCell(overlayButtons,
                             Settings::instance().overlay_options().buttons);
    overlayButtons->registerClickAction([this](View* view) {
        ButtonSelectingDialog* dialog = ButtonSelectingDialog::create(
            "settings/overlay_setup_message"_i18n, [this](auto buttons) {
                if (buttons.empty())
                    return;

                auto options = Settings::instance().overlay_options();
                options.buttons = buttons;
                Settings::instance().set_overlay_options(options);
                setupButtonsSelectorCell(overlayButtons, buttons);
            });

        dialog->open();
        return true;
    });

    mouseInputTime->init(
        "settings/overlay_time"_i18n,
        {"settings/overlay_zero_time"_i18n, "1", "2", "3", "4", "5"},
        Settings::instance().mouse_input_options().holdTime, [](int value) {
            auto options = Settings::instance().mouse_input_options();
            options.holdTime = value;
            Settings::instance().set_mouse_input_options(options);
        });

    mouseInputButtons->setText("settings/overlay_buttons"_i18n);
    setupButtonsSelectorCell(
        mouseInputButtons, Settings::instance().mouse_input_options().buttons);
    mouseInputButtons->registerClickAction([this](View* view) {
        ButtonSelectingDialog* dialog = ButtonSelectingDialog::create(
            "settings/mouse_input_setup_message"_i18n, [this](auto buttons) {
                auto options = Settings::instance().mouse_input_options();
                options.buttons = buttons;
                Settings::instance().set_mouse_input_options(options);
                setupButtonsSelectorCell(mouseInputButtons, buttons);
            });

        dialog->open();
        return true;
    });

    disconnectTime->init(
        "settings/disconnect_time"_i18n,
        {"settings/overlay_zero_time"_i18n, "1", "2", "3", "4", "5"},
        Settings::instance().disconnect_options().holdTime, [](int value) {
            auto options = Settings::instance().disconnect_options();
            options.holdTime = value;
            Settings::instance().set_disconnect_options(options);
        });

    disconnectButtons->setText("settings/overlay_buttons"_i18n);
    setupButtonsSelectorCell(
        disconnectButtons, Settings::instance().disconnect_options().buttons);
    disconnectButtons->registerClickAction([this](View*) {
        ButtonSelectingDialog* dialog = ButtonSelectingDialog::create(
            "settings/disconnect_setup_message"_i18n, [this](auto buttons) {
                auto options = Settings::instance().disconnect_options();
                options.buttons = buttons;
                Settings::instance().set_disconnect_options(options);
                setupButtonsSelectorCell(disconnectButtons, buttons);
            });

        dialog->open();
        return true;
    });

    std::vector<std::string> keyboardTypes = {
        "settings/keyboard_compact"_i18n, "settings/keyboard_fullsized"_i18n};
    keyboardType->setText("settings/keyboard_type"_i18n);
    keyboardType->setData(keyboardTypes);
    switch (Settings::instance().get_keyboard_type()) {
        GET_SETTINGS(keyboardType, COMPACT, 0);
        GET_SETTINGS(keyboardType, FULLSIZED, 1);
        DEFAULT;
    }
    keyboardType->getEvent()->subscribe([](int selected) {
        switch (selected) {
            SET_SETTING(0, set_keyboard_type(COMPACT));
            SET_SETTING(1, set_keyboard_type(FULLSIZED));
            DEFAULT;
        }
    });

    std::vector<std::string> keyboardFingersOptions = {
        "3", "4", "5", "hints/off"_i18n};
    keyboardFingers->setText("settings/keyboard_fingers"_i18n);
    keyboardFingers->setData(keyboardFingersOptions);
    switch (Settings::instance().get_keyboard_fingers()) {
        GET_SETTINGS(keyboardFingers, 3, 0);
        GET_SETTINGS(keyboardFingers, 4, 1);
        GET_SETTINGS(keyboardFingers, 5, 2);
        GET_SETTINGS(keyboardFingers, -1, 3);
        DEFAULT;
    }
    keyboardFingers->getEvent()->subscribe([](int selected) {
        switch (selected) {
            SET_SETTING(0, set_keyboard_fingers(3));
            SET_SETTING(1, set_keyboard_fingers(4));
            SET_SETTING(2, set_keyboard_fingers(5));
            SET_SETTING(3, set_keyboard_fingers(-1));
            DEFAULT;
        }
    });

    volumeAmplification->init(
        "settings/volume_amplification"_i18n,
        Settings::instance().get_volume_amplification(), [this](auto value) {
            Settings::instance().set_volume_amplification(value);

            if (!value && Settings::instance().get_volume() > 100)
                Settings::instance().set_volume(100);
        });

    touchscreenMouseMode->init("settings/touchscreen_mouse_mode"_i18n,
                               Settings::instance().touchscreen_mouse_mode(),
                               [this](bool value) {
                                   Settings::instance().set_touchscreen_mouse_mode(value);
                               });

    swapMouseKeys->init("settings/swap_mouse_keys"_i18n,
                        Settings::instance().swap_mouse_keys(),
                        [this](bool value) {
                            Settings::instance().set_swap_mouse_keys(value);
                        });

    swapMouseScroll->init("settings/swap_mouse_scroll"_i18n,
                          Settings::instance().swap_mouse_scroll(),
                          [this](bool value) {
                              Settings::instance().set_swap_mouse_scroll(value);
                          });

    float mouseProgress =
        (Settings::instance().get_mouse_speed_multiplier() / 100.0f);
    mouseSpeedSlider->getProgressEvent()->subscribe([this](float value) {
        float multiplier = value * 1.5f + 0.5f;
        std::stringstream stream;
        stream << std::fixed << std::setprecision(1) << multiplier;
        mouseSpeedHeader->setSubtitle("x" + stream.str());
        Settings::instance().set_mouse_speed_multiplier(value * 100);
    });
    mouseSpeedSlider->setProgress(mouseProgress);
    setupMouseScrollSettings(mouseScrollHeader, mouseScrollSlider);

    writeLog->init("settings/debugging_view"_i18n,
                   Settings::instance().write_log(), [](bool value) {
                       Settings::instance().set_write_log(value);
                       brls::Application::enableDebuggingView(value);
                   });

    streamStats->init("settings/stream_stats"_i18n,
                      {"hints/off"_i18n, "settings/stream_stats_compact"_i18n,
                       "settings/stream_stats_detailed"_i18n},
                      (int)Settings::instance().stream_stats_mode(),
                      [](int selected) {
                          Settings::instance().set_stream_stats_mode(
                              (StreamStatsMode)selected);
                      });

    addHint(resolution, "settings/hint_resolution"_i18n);
    addHint(codec, "settings/hint_codec"_i18n);
    addHint(optimal, "settings/hint_optimal"_i18n);
    addHint(pcAudio, "settings/hint_pc_audio"_i18n);
    addHint(overlayButtons, "settings/hint_overlay_buttons"_i18n);
    addHint(touchscreenMouseMode, "settings/hint_touchscreen_mouse_mode"_i18n);
}

void SettingsTab::addHint(brls::View* row, const std::string& text) {
    brls::Box* parent = row->getParent();
    auto& children = parent->getChildren();
    auto position = std::find(children.begin(), children.end(), row);

    auto* hint = new brls::Label();
    hint->setFontSize(15);
    hint->setTextColor(brls::Application::getTheme()["brls/header/subtitle"]);
    hint->setMarginLeft(brls::Application::getStyle()["brls/listitem/descriptionIndent"]);
    hint->setMarginBottom(8);
    hint->setText(text);
    parent->addView(hint, position - children.begin() + 1);
}

void SettingsTab::willAppear(bool resetState)
{
    Box::willAppear(resetState);
    mouseSpeedSlider->setProgress(Settings::instance().get_mouse_speed_multiplier() / 100.0f);
    refreshMouseScrollSettings(mouseScrollSlider);
}

void SettingsTab::updateDeadZoneItems() {
    if (Settings::instance().get_deadzone_stick_left() > 0) {
        deadzoneStickLeft->setDetailTextColor(Application::getTheme()["brls/list/listItem_value_color"]);
        deadzoneStickLeft->setDetailText(fmt::format("{}%", int(Settings::instance().get_deadzone_stick_left() * 100.f)));
    } else {
        deadzoneStickLeft->setDetailTextColor(Application::getTheme()["brls/text_disabled"]);
        deadzoneStickLeft->setDetailText("hints/off"_i18n);
    }

    if (Settings::instance().get_deadzone_stick_right() > 0) {
        deadzoneStickRight->setDetailTextColor(Application::getTheme()["brls/list/listItem_value_color"]);
        deadzoneStickRight->setDetailText(fmt::format("{}%", int(Settings::instance().get_deadzone_stick_right() * 100)));
    } else {
        deadzoneStickRight->setDetailTextColor(Application::getTheme()["brls/text_disabled"]);
        deadzoneStickRight->setDetailText("hints/off"_i18n);
    }
}

void SettingsTab::setupButtonsSelectorCell(
    brls::DetailCell* cell, std::vector<ControllerButton> buttons) {
    cell->setDetailText(getTextFromButtons(buttons));
    cell->setDetailTextColor(getColorFromButtons(buttons));
}

std::string
SettingsTab::getTextFromButtons(std::vector<ControllerButton> buttons) {
    std::string buttonsText = "";
    if (buttons.size() > 0) {
        for (int i = 0; i < buttons.size(); i++) {
            buttonsText += brls::Hint::getKeyIcon(buttons[i], true);
            if (i < buttons.size() - 1)
                buttonsText += " + ";
        }
    } else {
        buttonsText = "hints/off"_i18n;
    }
    return buttonsText;
}

NVGcolor
SettingsTab::getColorFromButtons(std::vector<brls::ControllerButton> buttons) {
    Theme theme = Application::getTheme();
    return buttons.empty() ? theme["brls/text_disabled"]
                           : theme["brls/list/listItem_value_color"];
}

void SettingsTab::confirmReset() {
    auto* dialog = new brls::Dialog("settings/reset_defaults_message"_i18n);
    dialog->addButton("common/cancel"_i18n, [] {});
    dialog->addButton("settings/reset_defaults"_i18n, [] {
        Settings::instance().reset_to_defaults();
        brls::Application::enableDebuggingView(Settings::instance().write_log());
        brls::Application::setSwapInputKeys(Settings::instance().swap_ui_keys());
        // Rebuild the tabs so this one shows the defaults.
        brls::sync([] { MainTabs::getInstanse()->refillTabs(); });
    });
    dialog->open();
}

SettingsTab::~SettingsTab() { Settings::instance().save(); }

brls::View* SettingsTab::create() { return new SettingsTab(); }

#ifdef __SWITCH2__
void SettingsTab::updateHwDecoding(VideoCodec selectedCodec) {
    const bool hardware = codecFormats(selectedCodec) & Switch2VideoDecoder::hardwareFormats();
    hwDecoding->setOn(hardware);
    hwDecoding->setEnabled(false);
}

void SettingsTab::updateFpsHint() {
    std::string hint = "settings/hint_fps"_i18n;
    if (Settings::instance().resolution() == 2160)
        hint = "settings/fps_fixed_for_4k"_i18n;
    else if (Settings::instance().fps() > 60 && !displayRunsAt120Hz())
        hint = "settings/fps_needs_120hz"_i18n;

    fpsHint->setText(hint);
}
#endif
