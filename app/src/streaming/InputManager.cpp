
#ifdef __SWITCH__
#include <switch.h>
#include <borealis/platforms/switch/switch_input.hpp>
#endif

#include "InputManager.hpp"
#include "Limelight.h"
#include "Settings.hpp"
#include <borealis.hpp>
#include <streaming_view.hpp>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>

using namespace brls;

namespace {
constexpr float STICK_SCROLL_DEADZONE = 0.2f;
constexpr float MOONLIGHT_WHEEL_DELTA = 120.0f;
constexpr auto DESKTOP_SCROLL_GESTURE_TIMEOUT =
    std::chrono::milliseconds(600);
constexpr uint32_t SUPPORTED_BUTTONS =
    A_FLAG | B_FLAG | X_FLAG | Y_FLAG | UP_FLAG | DOWN_FLAG | LEFT_FLAG |
    RIGHT_FLAG | LB_FLAG | RB_FLAG | PLAY_FLAG | BACK_FLAG | LS_CLK_FLAG |
    RS_CLK_FLAG | SPECIAL_FLAG;
constexpr uint16_t CONTROLLER_CAPABILITIES =
    LI_CCAP_RUMBLE | LI_CCAP_TRIGGER_RUMBLE | LI_CCAP_ACCEL | LI_CCAP_GYRO;
constexpr int ONSCREEN_PAD = GAMEPADS_MAX;
constexpr int CONTROLLER_SLOTS = GAMEPADS_MAX + 1;
constexpr uint32_t ONSCREEN_PAD_BUTTONS = SUPPORTED_BUTTONS & ~SPECIAL_FLAG;

float applyStickScrollDeadzone(float axis, float configuredDeadzone) {
    float deadzone = std::fmax(STICK_SCROLL_DEADZONE, configuredDeadzone);
    return std::fabs(axis) < deadzone ? 0.f : axis;
}
}

float fsqrt_(float f) {
    int i = *(int *)&f;
    i = (i >> 1) + 0x1fbb67ae;
    float f1 = *(float *)&i;
    return 0.5F * (f1 + f / f1);

}

MoonlightInputManager::MoonlightInputManager() {
    auto inputManager = brls::Application::getPlatform()->getInputManager();

    inputManager
        ->getMouseCusorOffsetChanged()
        ->subscribe([this](brls::Point offset) {
            if (!inputEnabled) return;

            if (offset.x != 0 || offset.y != 0) {
                float multiplier =
                        (float) Settings::instance().get_mouse_speed_multiplier() / 100.f *
                        1.5f + 0.5f;

                if (!this->inputDropped) {
                    sendRelativeMouseMove(
                        brls::Point(offset.x * multiplier,
                                    offset.y * multiplier));
                }
            }
        });

    inputManager
        ->getMouseScrollOffsetChanged()
        ->subscribe([this](brls::Point scroll) {
            if (!inputEnabled) return;
            handleDesktopMouseScroll(scroll);
        });

    inputManager
        ->getKeyboardKeyStateChanged()
        ->subscribe([this](brls::KeyState state) {
            if (!inputEnabled) return;

            int vkKey = MoonlightInputManager::glfwKeyToVKKey(state.key);
            if (vkKey == 0) return;
            char modifiers = state.mods;
            LiSendKeyboardEvent(vkKey,
                                state.pressed ? KEY_ACTION_DOWN : KEY_ACTION_UP,
                                modifiers);
        });

    inputManager
        ->getControllerSensorStateChanged()
        ->subscribe([this](brls::SensorEvent event) {
            if (!inputEnabled) return;
            
            switch (event.type) {
                case brls::SensorEventType::ACCEL:
                    LiSendControllerMotionEvent((uint8_t)event.controllerIndex, LI_MOTION_TYPE_ACCEL, event.data[0], event.data[1], event.data[2]);
                    break;
                case brls::SensorEventType::GYRO:
                    // Convert rad/s to deg/s
                    LiSendControllerMotionEvent((uint8_t)event.controllerIndex, LI_MOTION_TYPE_GYRO, 
                        event.data[0] * 57.2957795f, 
                        event.data[1] * 57.2957795f, 
                        event.data[2] * 57.2957795f);
                    break;
            }
        });
}

void MoonlightInputManager::handleDesktopMouseScroll(brls::Point scroll) {
    const auto now = std::chrono::steady_clock::now();
    if (lastDesktopScrollEvent.time_since_epoch().count() == 0 ||
        now - lastDesktopScrollEvent > DESKTOP_SCROLL_GESTURE_TIMEOUT) {
        desktopScrollAxis = DesktopScrollAxis::None;
        pendingHorizontalScroll = 0;
        pendingHorizontalScrollEvents = 0;
    }
    lastDesktopScrollEvent = now;

    // Trackpads frequently emit a small perpendicular component. Some virtual
    // mouse drivers quantize that component into a full wheel tick, so lock a
    // gesture to one axis instead of forwarding diagonal jitter to the host.
    if (scroll.y != 0 &&
        (scroll.x == 0 || std::fabs(scroll.y) >= std::fabs(scroll.x))) {
        desktopScrollAxis = DesktopScrollAxis::Vertical;
        pendingHorizontalScroll = 0;
        pendingHorizontalScrollEvents = 0;
        sendMouseScroll({0, scroll.y});
        return;
    }

    if (scroll.x == 0 || desktopScrollAxis == DesktopScrollAxis::Vertical)
        return;

    if (desktopScrollAxis == DesktopScrollAxis::None) {
        pendingHorizontalScroll += scroll.x;
        pendingHorizontalScrollEvents++;

        // A single isolated horizontal tick is normally diagonal jitter.
        // Buffer it until a second tick confirms an intentional gesture.
        if (pendingHorizontalScrollEvents < 2)
            return;

        desktopScrollAxis = DesktopScrollAxis::Horizontal;
        scroll.x = pendingHorizontalScroll;
        pendingHorizontalScroll = 0;
        pendingHorizontalScrollEvents = 0;
    }

    sendMouseScroll({scroll.x, 0});
}

void MoonlightInputManager::sendMouseScroll(brls::Point scroll)
{
    const float sensitivity = Settings::instance().get_mouse_scroll_multiplier();
    const auto now          = std::chrono::steady_clock::now();
    if (sensitivity != loggedScrollSensitivity)
    {
        brls::Logger::info("MOUSE_SCROLL: sensitivity={:.2f}", sensitivity);
        loggedScrollSensitivity = sensitivity;
        scrollLogInput          = { };
        scrollLogSentX = scrollLogSentY = 0;
        scrollLogEvents                 = 0;
        lastScrollLog                   = now;
    }
    scrollLogInput.x += scroll.x;
    scrollLogInput.y += scroll.y;
    ++scrollLogEvents;
    if (lastScrollLog.time_since_epoch().count() == 0)
        lastScrollLog = now;
    desktopScrollRemainder.x += scroll.x * MOONLIGHT_WHEEL_DELTA * sensitivity;
    desktopScrollRemainder.y += scroll.y * MOONLIGHT_WHEEL_DELTA * sensitivity;

#ifdef __SWITCH2__
    // Some host applications round every small packet to a whole wheel click.
    // Accumulate fractional Joy-Con scrolling here so sensitivity controls rate.
    constexpr int quantum = 120;
#else
    constexpr int quantum = 1;
#endif
    constexpr float minimum = (std::numeric_limits<short>::min() / quantum) * quantum;
    constexpr float maximum = (std::numeric_limits<short>::max() / quantum) * quantum;
    const int horizontal
        = static_cast<int>(std::clamp(std::trunc(desktopScrollRemainder.x / quantum) * quantum, minimum, maximum));
    const int vertical
        = static_cast<int>(std::clamp(std::trunc(desktopScrollRemainder.y / quantum) * quantum, minimum, maximum));

    if (horizontal != 0)
    {
        desktopScrollRemainder.x -= horizontal;
        const int result = LiSendHighResHScrollEvent(static_cast<short>(horizontal));
        if (result < 0)
            brls::Logger::warning("Failed to queue horizontal mouse scroll: {}", result);
        else
            scrollLogSentX += horizontal;
    }

    if (vertical != 0)
    {
        desktopScrollRemainder.y -= vertical;
        const int result = LiSendHighResScrollEvent(static_cast<short>(vertical));
        if (result < 0)
            brls::Logger::warning("Failed to queue vertical mouse scroll: {}", result);
        else
            scrollLogSentY += vertical;
    }
    if (now - lastScrollLog >= std::chrono::seconds(1))
    {
        brls::Logger::info("MOUSE_SCROLL: sensitivity={:.2f} quantum={} events={} wheelX={:.4f} wheelY={:.4f} "
                           "queuedX={} queuedY={} pendingX={:.4f} pendingY={:.4f}",
            sensitivity, quantum, scrollLogEvents, scrollLogInput.x, scrollLogInput.y, scrollLogSentX, scrollLogSentY,
            desktopScrollRemainder.x, desktopScrollRemainder.y);
        scrollLogInput = { };
        scrollLogSentX = scrollLogSentY = 0;
        scrollLogEvents                 = 0;
        lastScrollLog                   = now;
    }
}

void MoonlightInputManager::sendRelativeMouseMove(brls::Point offset) {
    desktopMouseRemainder.x += offset.x;
    desktopMouseRemainder.y += offset.y;

    short deltaX = static_cast<short>(std::trunc(desktopMouseRemainder.x));
    short deltaY = static_cast<short>(std::trunc(desktopMouseRemainder.y));

    if (deltaX == 0 && deltaY == 0) {
        return;
    }

    desktopMouseRemainder.x -= deltaX;
    desktopMouseRemainder.y -= deltaY;

    LiSendMouseMoveEvent(deltaX, deltaY);
}

void MoonlightInputManager::reloadButtonMappingLayout() {
    KeyMappingLayout layout = (*Settings::instance().get_mapping_laouts())
        [Settings::instance().get_current_mapping_layout()];
    for (int i = 0; i < _BUTTON_MAX; i++) {
        if (layout.mapping.count(i) == 1) {
            mappingButtons[i] = (brls::ControllerButton)layout.mapping.at(i);
        } else {
            mappingButtons[i] = (brls::ControllerButton)i;
        }
    }
}

void MoonlightInputManager::updateTouchScreenPanDelta(
    brls::PanGestureStatus panStatus) {
    this->panStatus = panStatus;
}

void MoonlightInputManager::handleRumble(unsigned short controller,
                                         unsigned short lowFreqMotor,
                                         unsigned short highFreqMotor) {
    brls::Logger::debug("Rumble {} {}", lowFreqMotor, highFreqMotor);

    if (controller >= GAMEPADS_MAX) {
        brls::Logger::warning("Ignoring rumble for out-of-range controller {}", controller);
        return;
    }

    float rumbleMultiplier = Settings::instance().get_rumble_force();

    std::lock_guard lock(rumbleMutex);
    auto& rumble = rumbleCache[controller];
    rumble.lowFreqMotor = lowFreqMotor * rumbleMultiplier;
    rumble.highFreqMotor = highFreqMotor * rumbleMultiplier;

    if (!rumbleEnabled)
        return;

    brls::Application::getPlatform()->getInputManager()->sendRumble(
        controller, rumble.lowFreqMotor, rumble.highFreqMotor,
        rumble.leftTriggerMotor, rumble.rightTriggerMotor);
}

void MoonlightInputManager::handleRumbleTriggers(uint16_t controllerNumber, 
                                                  uint16_t leftTriggerMotor, 
                                                  uint16_t rightTriggerMotor) {
    brls::Logger::debug("Rumble Trigger {} {}", leftTriggerMotor, rightTriggerMotor);

    if (controllerNumber >= GAMEPADS_MAX) {
        brls::Logger::warning("Ignoring trigger rumble for out-of-range controller {}", controllerNumber);
        return;
    }

    float rumbleMultiplier = Settings::instance().get_rumble_force();

    std::lock_guard lock(rumbleMutex);
    auto& rumble = rumbleCache[controllerNumber];
    rumble.leftTriggerMotor = leftTriggerMotor * rumbleMultiplier;
    rumble.rightTriggerMotor = rightTriggerMotor * rumbleMultiplier;

    if (!rumbleEnabled)
        return;

    brls::Application::getPlatform()->getInputManager()->sendRumble(
        controllerNumber, rumble.lowFreqMotor, rumble.highFreqMotor,
        rumble.leftTriggerMotor, rumble.rightTriggerMotor);
}

void MoonlightInputManager::setRumbleEnabled(bool enabled) {
    // Keep the flag, cache, and hardware sends under the same lock so that
    // a callback cannot send rumble after the pause has stopped the motors.
    std::lock_guard lock(rumbleMutex);
    if (rumbleEnabled == enabled)
        return;
    rumbleEnabled = enabled;
    if (enabled)
        return;

    // The host only sends rumble when it changes, so a motor left running
    // while the stream is paused would keep going until the game stops it.
    auto* inputManager = brls::Application::getPlatform()->getInputManager();
    for (unsigned short i = 0; i < GAMEPADS_MAX; i++) {
        rumbleCache[i] = {};
        inputManager->sendRumble(i, 0, 0, 0, 0);
    }
}

void MoonlightInputManager::dropInput() {
    if (inputDropped)
        return;

    desktopMouseRemainder = {0, 0};
    desktopScrollRemainder = {0, 0};
    scrollLogInput = {0, 0};
    scrollLogSentX = scrollLogSentY = 0;
    scrollLogEvents = 0;
    loggedScrollSensitivity = -1;
    lastScrollLog = {};
    pendingHorizontalScroll = 0;
    pendingHorizontalScrollEvents = 0;
    desktopScrollAxis = DesktopScrollAxis::None;
    lastDesktopScrollEvent = {};
    for (auto& holds : comboHolds)
        for (auto& hold : holds)
            hold = {};

    bool res = true;
    // Drop gamepad state
    for (short i = 0; i < CONTROLLER_SLOTS; i++) {
        if (announcedControllers & (1 << i))
            res &= LiSendMultiControllerEvent(i, announcedControllers, 0, 0, 0,
                                              0, 0, 0, 0) == 0;
    }

    // Drop touchscreen mouse state
    LiSendMouseButtonEvent(BUTTON_ACTION_RELEASE,BUTTON_MOUSE_LEFT);
    mouseTouchId.reset();

    // Drop touchscreen state
    for (auto id: activeTouchIDs) {
        LiSendTouchEvent(LI_TOUCH_EVENT_CANCEL, id.first, 0, 0, 0, 0, 0, LI_ROT_UNKNOWN);
    }
    activeTouchIDs.clear();

    // Drop keyboard state
    for (int i = BRLS_KBD_KEY_SPACE; i < BrlsKeyboardScancode::BRLS_KBD_KEY_LAST; i++)  {
        short vkKey = MoonlightInputManager::glfwKeyToVKKey((BrlsKeyboardScancode)i);
        if (vkKey != 0)
            LiSendKeyboardEvent(vkKey, KEY_ACTION_UP, 0);
    }

    inputDropped = res;
}

GamepadState MoonlightInputManager::getControllerState(int controllerNum,
                                                       bool specialKey) {
    brls::ControllerState rawController{};
    brls::ControllerState controller{};

    brls::Application::setSwapHalfJoyconStickToDpad(Settings::instance().swap_joycon_stick_to_dpad());
    brls::Application::getPlatform()->getInputManager()->updateControllerState(&rawController, controllerNum);
    holdBackHeldWhileDisabled(controllerNum, rawController);
    holdBackLocalCombos(controllerNum, rawController);
#ifdef __SWITCH__
    auto* switchInput = static_cast<brls::SwitchInputManager*>(brls::Application::getPlatform()->getInputManager());
    controller = switchInput->isHalfJoyConMappingActive(controllerNum) ? rawController : mapController(rawController);
#else
    controller = mapController(rawController);
#endif

    // Use axis or button if axis is not available (equals 0)
    float lzAxis
        = controller.axes[LEFT_Z] > 0 ? controller.axes[LEFT_Z] : (controller.buttons[brls::BUTTON_LT] ? 1.f : 0.f);
    float rzAxis = controller.axes[RIGHT_Z] > 0 ? controller.axes[RIGHT_Z] : (controller.buttons[brls::BUTTON_RT] ? 1.f : 0.f);

    // Truncate dead zones
    float leftStickDeadzone = Settings::instance().get_deadzone_stick_left();
    float rightStickDeadzone = Settings::instance().get_deadzone_stick_right();

    float leftXAxis = controller.axes[brls::LEFT_X];
    float leftYAxis = controller.axes[brls::LEFT_Y];
    float rightXAxis = controller.axes[brls::RIGHT_X];
    float rightYAxis = controller.axes[brls::RIGHT_Y];

    if (leftStickDeadzone > 0) {
        float magnitude = fsqrt_(leftXAxis * leftXAxis + leftYAxis * leftYAxis);
        if (magnitude < leftStickDeadzone) {
            leftXAxis = 0;
            leftYAxis = 0;
        }
    }

    if (rightStickDeadzone > 0) {
        float magnitude = fsqrt_(rightXAxis * rightXAxis + rightYAxis * rightYAxis);
        if (magnitude < rightStickDeadzone) {
            rightXAxis = 0;
            rightYAxis = 0;
        }
    }

    GamepadState gamepadState{
        .buttonFlags = 0,
        .leftTrigger = static_cast<unsigned char>(
            0xFF * (!specialKey ? lzAxis : 0)),
        .rightTrigger = static_cast<unsigned char>(
            0xFF * (!specialKey ? rzAxis : 0)),
        .leftStickX = static_cast<short>(
            0x7FFF * (!specialKey ? leftXAxis : 0)),
        .leftStickY = static_cast<short>(
            -0x7FFF * (!specialKey ? leftYAxis : 0)),
        .rightStickX = static_cast<short>(
            0x7FFF * (!specialKey ? rightXAxis : 0)),
        .rightStickY = static_cast<short>(
            -0x7FFF * (!specialKey ? rightYAxis : 0)),
    };

    brls::ControllerButton a = brls::BUTTON_A;
    brls::ControllerButton b = brls::BUTTON_B;
    brls::ControllerButton x = brls::BUTTON_X;
    brls::ControllerButton y = brls::BUTTON_Y;

#define SET_GAME_PAD_STATE(LIMELIGHT_KEY, GAMEPAD_BUTTON)                      \
    controller.buttons[GAMEPAD_BUTTON]                                         \
        ? (gamepadState.buttonFlags |= LIMELIGHT_KEY)                          \
        : (gamepadState.buttonFlags &= ~LIMELIGHT_KEY);

    // A real D-pad can't press opposite directions together, so don't send
    // them to the host.
    if (controller.buttons[brls::BUTTON_UP] && controller.buttons[brls::BUTTON_DOWN])
        controller.buttons[brls::BUTTON_UP] = controller.buttons[brls::BUTTON_DOWN] = false;
    if (controller.buttons[brls::BUTTON_LEFT] && controller.buttons[brls::BUTTON_RIGHT])
        controller.buttons[brls::BUTTON_LEFT] = controller.buttons[brls::BUTTON_RIGHT] = false;

    SET_GAME_PAD_STATE(UP_FLAG, brls::BUTTON_UP);
    SET_GAME_PAD_STATE(DOWN_FLAG, brls::BUTTON_DOWN);
    SET_GAME_PAD_STATE(LEFT_FLAG, brls::BUTTON_LEFT);
    SET_GAME_PAD_STATE(RIGHT_FLAG, brls::BUTTON_RIGHT);

#ifdef __SWITCH__
    SET_GAME_PAD_STATE(A_FLAG, b);
    SET_GAME_PAD_STATE(B_FLAG, a);
    SET_GAME_PAD_STATE(X_FLAG, y);
    SET_GAME_PAD_STATE(Y_FLAG, x);
#else
    SET_GAME_PAD_STATE(A_FLAG, a);
    SET_GAME_PAD_STATE(B_FLAG, b);
    SET_GAME_PAD_STATE(X_FLAG, x);
    SET_GAME_PAD_STATE(Y_FLAG, y);
#endif

    SET_GAME_PAD_STATE(BACK_FLAG, brls::BUTTON_BACK);
    SET_GAME_PAD_STATE(PLAY_FLAG, brls::BUTTON_START);

    SET_GAME_PAD_STATE(LB_FLAG, brls::BUTTON_LB);
    SET_GAME_PAD_STATE(RB_FLAG, brls::BUTTON_RB);

    SET_GAME_PAD_STATE(LS_CLK_FLAG, brls::BUTTON_LSB);
    SET_GAME_PAD_STATE(RS_CLK_FLAG, brls::BUTTON_RSB);

    auto guideKeys = Settings::instance().guide_key_options().buttons;
    bool guideCombo = !guideKeys.empty();
    for (auto key : guideKeys)
        guideCombo &= controller.buttons[key];

    if (guideCombo ||
        lastGamepadStates[controllerNum].buttonFlags & SPECIAL_FLAG)
        gamepadState.buttonFlags = 0;

    bool guidePressed = guideCombo || controller.buttons[brls::BUTTON_GUIDE];
    guidePressed ? (gamepadState.buttonFlags |= SPECIAL_FLAG)
               : (gamepadState.buttonFlags &= ~SPECIAL_FLAG);

    return gamepadState;
}

void MoonlightInputManager::setInputEnabled(bool enabled) {
    if (inputEnabled && !enabled) {
        for (auto& held : heldWhileDisabled)
            held = ~0U;
    }
    inputEnabled = enabled;
}

// A button still down from the overlay, like the A that closed it, reaches
// the host only after it is let go and pressed again.
void MoonlightInputManager::holdBackHeldWhileDisabled(
    int controllerNum, brls::ControllerState& controller) {
    if (controllerNum < 0 || controllerNum >= GAMEPADS_MAX)
        return;

    uint32_t& held = heldWhileDisabled[controllerNum];
    for (int i = 0; i < brls::_BUTTON_MAX; i++) {
        if (!controller.buttons[i])
            held &= ~(1U << i);
        else if (held & (1U << i))
            controller.buttons[i] = false;
    }
}

uint32_t ComboHold::update(uint32_t buttons, uint32_t combo,
                           std::chrono::steady_clock::time_point now) {
    constexpr auto window = std::chrono::milliseconds(60);
    const uint32_t held = buttons & combo;
    const uint32_t others = buttons & ~combo;

    if (held == combo) {
        *this = {};
        suppressed = combo;
        return others;
    }

    // A tap shorter than the window still reaches the host, as a press now
    // and a release on the next frame.
    const uint32_t tapped = waiting & ~held;
    forwarded &= held;
    suppressed &= held;
    const uint32_t fresh = held & ~forwarded & ~suppressed & ~waiting;
    if (fresh)
        since = now;
    waiting = (waiting & held) | fresh;
    if (waiting && now - since >= window) {
        forwarded |= waiting;
        waiting = 0;
    }
    return others | forwarded | tapped;
}

void MoonlightInputManager::holdBackLocalCombos(
    int controllerNum, brls::ControllerState& controller) {
    if (controllerNum < 0 || controllerNum >= GAMEPADS_MAX)
        return;

    const KeyComboOptions combos[] = {
        Settings::instance().overlay_options(),
        Settings::instance().mouse_input_options(),
        Settings::instance().disconnect_options(),
    };

    uint32_t buttons = 0;
    for (int i = 0; i < brls::_BUTTON_MAX; i++)
        buttons |= controller.buttons[i] ? 1U << i : 0;

    const auto now = std::chrono::steady_clock::now();
    uint32_t forwarded = buttons;
    for (int i = 0; i < 3; i++) {
        uint32_t combo = 0;
        for (auto button : combos[i].buttons)
            combo |= 1U << button;

        // A single button is the whole combo, so it is left to the host.
        if ((combo & (combo - 1)) == 0)
            continue;
        forwarded &= comboHolds[controllerNum][i].update(buttons, combo, now);
    }

    for (int i = 0; i < brls::_BUTTON_MAX; i++)
        controller.buttons[i] = forwarded & (1U << i);
}

void MoonlightInputManager::handleControllers(bool specialKey) {
    const bool newStream = resetControllers.exchange(false);
    const short connected = connectedControllers();
    // Player 1 stays on the host, so a game keeps its pad while controllers
    // are swapped.
    const short mask = connected | 0x1 | (onscreenPad ? 1 << ONSCREEN_PAD : 0);

    if (newStream) {
        // Free any pad an earlier session left on the host, then announce
        // every player again with its type and capabilities.
        for (int i = 0; i < CONTROLLER_SLOTS; i++)
            LiSendMultiControllerEvent(i, 0, 0, 0, 0, 0, 0, 0, 0);
        announcedControllers = 0;
    }

    for (int i = 0; i < CONTROLLER_SLOTS; i++) {
        const short bit = 1 << i;
        const bool present = mask & bit;
        const bool announced = announcedControllers & bit;

        if (present && !announced) {
            // The on-screen pad has no motion sensors or motors of its own,
            // so it goes to the host as a plain Xbox controller.
            const bool onscreen = i == ONSCREEN_PAD;
            if (LiSendControllerArrivalEvent(
                    i, mask, onscreen ? LI_CTYPE_XBOX : LI_CTYPE_UNKNOWN,
                    onscreen ? ONSCREEN_PAD_BUTTONS : SUPPORTED_BUTTONS,
                    onscreen ? 0 : CONTROLLER_CAPABILITIES) == 0) {
                announcedControllers |= bit;
                lastGamepadStates[i] = {};
                Logger::info("StreamingView: player {} arrived, mask {:#x}", i + 1, mask);
            }
        } else if (!present && announced) {
            // A released state without the pad's bit removes it, so the
            // host doesn't keep buttons it held.
            if (LiSendMultiControllerEvent(i, mask, 0, 0, 0, 0, 0, 0, 0) == 0) {
                announcedControllers &= ~bit;
                lastGamepadStates[i] = {};
                Logger::info("StreamingView: player {} removed, mask {:#x}", i + 1, mask);
            }
        }
    }

    for (int i = 0; i < CONTROLLER_SLOTS; i++) {
        if (!(announcedControllers & (1 << i)))
            continue;

        GamepadState gamepadState;
        if (i == ONSCREEN_PAD)
            gamepadState = onscreenPad.value_or(GamepadState{});
        else if (connected & (1 << i))
            gamepadState = getControllerState(i, specialKey);

        if (newStream || !gamepadState.is_equal(lastGamepadStates[i])) {
            lastGamepadStates[i] = gamepadState;

            if (LiSendMultiControllerEvent(
                    i, announcedControllers, gamepadState.buttonFlags,
                    gamepadState.leftTrigger, gamepadState.rightTrigger,
                    gamepadState.leftStickX, gamepadState.leftStickY,
                    gamepadState.rightStickX, gamepadState.rightStickY) != 0)
                brls::Logger::info("StreamingView: error sending input data");
        }
    }
}

void MoonlightInputManager::handleInput(bool ignoreTouch) {
    inputDropped = false;
    static brls::ControllerState rawController;
    static brls::ControllerState controller;
    static brls::RawMouseState mouse;

    brls::Application::getPlatform()
            ->getInputManager()
            ->updateUnifiedControllerState(&rawController);
    brls::Application::getPlatform()->getInputManager()->updateMouseStates(
            &mouse);
    controller = mapController(rawController);

    std::vector<brls::RawTouchState> states;
    brls::Application::getPlatform()->getInputManager()->updateTouchStates(&states);

    //Do not use gamepad for mouse controll assist if touchscreen mode enabled
    const auto freeTouches = std::count_if(states.begin(), states.end(), [this](const brls::RawTouchState& touch) {
        return !onscreenPadTouches.count(touch.fingerId);
    });
    bool specialKey = !ignoreTouch && !Settings::instance().direct_touch() && freeTouches == 1;

    handleControllers(specialKey);

    float stickScrolling = 0;
    if (specialKey) {
        stickScrolling =
                applyStickScrollDeadzone(controller.axes[brls::LEFT_Y],
                                         Settings::instance().get_deadzone_stick_left()) +
                applyStickScrollDeadzone(controller.axes[brls::RIGHT_Y],
                                         Settings::instance().get_deadzone_stick_right());
    }

    static MouseStateS lastMouseState;

    MouseStateS mouseState;
    if (!Settings::instance().direct_touch()) {
        mouseState = {
                .scroll_y = stickScrolling,
                .l_pressed = (specialKey && controller.buttons[brls::BUTTON_RT]) || mouse.leftButton,
                .m_pressed = mouse.middleButton,
                .r_pressed = (specialKey && controller.buttons[brls::BUTTON_LT]) || mouse.rightButton
        };
    } else {
        mouseState = {
                .scroll_y = 0,
                .l_pressed = mouse.leftButton,
                .m_pressed = mouse.middleButton,
                .r_pressed = mouse.rightButton
        };
    }

    if (Settings::instance().swap_mouse_scroll())
        mouseState.scroll_y *= -1;

    if (mouseState.l_pressed != lastMouseState.l_pressed) {
        lastMouseState.l_pressed = mouseState.l_pressed;
        auto lb = Settings::instance().swap_mouse_keys() ? BUTTON_MOUSE_RIGHT
                                                         : BUTTON_MOUSE_LEFT;
        LiSendMouseButtonEvent(mouseState.l_pressed ? BUTTON_ACTION_PRESS
                                                    : BUTTON_ACTION_RELEASE,
                               lb);
        if (!mouseState.l_pressed)
            Logger::debug("Release key lmb");
    }

    if (mouseState.m_pressed != lastMouseState.m_pressed) {
        lastMouseState.m_pressed = mouseState.m_pressed;
        LiSendMouseButtonEvent(mouseState.m_pressed ? BUTTON_ACTION_PRESS
                                                    : BUTTON_ACTION_RELEASE,
                               BUTTON_MOUSE_MIDDLE);
    }

    if (mouseState.r_pressed != lastMouseState.r_pressed) {
        lastMouseState.r_pressed = mouseState.r_pressed;
        auto rb = Settings::instance().swap_mouse_keys() ? BUTTON_MOUSE_LEFT
                                                         : BUTTON_MOUSE_RIGHT;
        LiSendMouseButtonEvent(mouseState.r_pressed ? BUTTON_ACTION_PRESS
                                                    : BUTTON_ACTION_RELEASE,
                               rb);
    }

    std::chrono::high_resolution_clock::time_point timeNow =
            std::chrono::high_resolution_clock::now();
    static std::chrono::high_resolution_clock::time_point timeStamp = timeNow;

    auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(
            timeNow - timeStamp)
            .count();
    if (mouseState.scroll_y != 0 &&
        (float) duration > 550 - std::fabs(mouseState.scroll_y) * 500) {
        timeStamp = timeNow;
        brls::Logger::info("Scroll sended: {}", mouseState.scroll_y);
        lastMouseState.scroll_y = mouseState.scroll_y;
        sendMouseScroll({0, mouseState.scroll_y > 0 ? 1.0f : -1.0f});
    }

    if (!Settings::instance().direct_touch()) {
        // Do not process touch events, useful if onscreen keyboard is presented
        if (ignoreTouch) { return; }

        if (panStatus.has_value()) {
            float multiplier =
                    Settings::instance().get_mouse_speed_multiplier() / 100.f * 1.5f +
                    0.5f;
            LiSendMouseMoveEvent(-panStatus->delta.x * multiplier,
                                 -panStatus->delta.y * multiplier);
            panStatus.reset();
        }
    } else {
        uint8_t eventType;

        auto touches = brls::Application::currentTouchState;
        for (int i = 0; i < touches.size(); i++) {
            auto touch = touches[i];
            if (touch.view && touch.view->hasParent() && dynamic_cast<StreamingView*>(touch.view->getParent()) == nullptr) return;
            if (onscreenPadTouches.count(touch.fingerId)) continue;

            if (Settings::instance().touch_as_mouse()) {
                sendTouchAsMouse(touch);
                continue;
            }

            switch (touch.phase) {
                case TouchPhase::START:
                    eventType = LI_TOUCH_EVENT_DOWN;
                    break;
                case TouchPhase::STAY:
                    eventType = LI_TOUCH_EVENT_MOVE;
                    break;
                case TouchPhase::END:
                    eventType = LI_TOUCH_EVENT_UP;
                    break;
                case TouchPhase::NONE:
                    eventType = LI_TOUCH_EVENT_CANCEL;
                    break;
            }

            if (touch.phase != TouchPhase::NONE) {
                activeTouchIDs.insert(std::pair(touch.fingerId, true));
            } else {
                activeTouchIDs.erase(touch.fingerId);
            }

            const float width = Application::contentWidth;
            const float height = Application::contentHeight;
            const uint16_t rotation = touch.rotation < 0 ? LI_ROT_UNKNOWN : touch.rotation;
            if (LiSendTouchEvent(eventType, touch.fingerId, touch.position.x / width,
                                 touch.position.y / height, touch.pressure,
                                 touch.contactSize.width / width,
                                 touch.contactSize.height / height, rotation) ==
                LI_ERR_UNSUPPORTED) {
                if (!touchFallbackNoticeShown.exchange(true)) {
                    brls::Logger::info("Host takes no touch input, touch moves the mouse instead");
                    brls::Application::notify("streaming/touch_unsupported"_i18n);
                }
                sendTouchAsMouse(touch);
            }
        }
    }
}

// The first finger down moves the host's pointer to where it touches and
// holds the left button until it lifts. Other fingers are ignored meanwhile.
void MoonlightInputManager::sendTouchAsMouse(const brls::TouchState& touch) {
    if (!mouseTouchId && touch.phase == TouchPhase::START)
        mouseTouchId = touch.fingerId;
    if (mouseTouchId != touch.fingerId)
        return;

    if (touch.phase != TouchPhase::NONE)
        LiSendMousePositionEvent(touch.position.x, touch.position.y,
                                 Application::contentWidth,
                                 Application::contentHeight);

    if (touch.phase == TouchPhase::START) {
        LiSendMouseButtonEvent(BUTTON_ACTION_PRESS, BUTTON_MOUSE_LEFT);
    } else if (touch.phase == TouchPhase::END || touch.phase == TouchPhase::NONE) {
        LiSendMouseButtonEvent(BUTTON_ACTION_RELEASE, BUTTON_MOUSE_LEFT);
        mouseTouchId.reset();
    }
}

short MoonlightInputManager::connectedControllers() {
    unsigned mask = brls::Application::getPlatform()
                        ->getInputManager()
                        ->getControllersConnectedMask();
    return mask & ((1U << GAMEPADS_MAX) - 1);
}

brls::ControllerState
MoonlightInputManager::mapController(brls::ControllerState controller) {
    brls::ControllerState result{};

    std::fill(result.buttons, result.buttons + sizeof(result.buttons), false);

    for (int i = 0; i < _AXES_MAX; i++)
        result.axes[i] = controller.axes[i];

    for (int i = 0; i < _BUTTON_MAX; i++) {
        result.buttons[mappingButtons[i]] |= controller.buttons[i];
    }

    return result;
}

void MoonlightInputManager::leftMouseClick() {
    LiSendMouseButtonEvent(BUTTON_ACTION_PRESS, BUTTON_MOUSE_LEFT);
    LiSendMouseButtonEvent(BUTTON_ACTION_RELEASE, BUTTON_MOUSE_LEFT);
}

void MoonlightInputManager::rightMouseClick() {
    LiSendMouseButtonEvent(BUTTON_ACTION_PRESS, BUTTON_MOUSE_RIGHT);
    LiSendMouseButtonEvent(BUTTON_ACTION_RELEASE, BUTTON_MOUSE_RIGHT);
}

short MoonlightInputManager::glfwKeyToVKKey(BrlsKeyboardScancode key) {
    if (BRLS_KBD_KEY_F1 <= key && key <= BRLS_KBD_KEY_F12)
        return key - BRLS_KBD_KEY_F1 + 0x70;

    if (BRLS_KBD_KEY_F13 <= key && key <= BRLS_KBD_KEY_F24)
        return key - BRLS_KBD_KEY_F13 + 0x7C;

    if (BRLS_KBD_KEY_KP_0 <= key && key <= BRLS_KBD_KEY_KP_9)
        return key - BRLS_KBD_KEY_KP_0 + 0x60;

    switch (key) {
    case BRLS_KBD_KEY_BACKSPACE:
        return 0x08;
    case BRLS_KBD_KEY_SEMICOLON:
        return 0xBA;
    case BRLS_KBD_KEY_EQUAL:
        return 0xBB;
    case BRLS_KBD_KEY_COMMA:
        return 0xBC;
    case BRLS_KBD_KEY_MINUS:
        return 0xBD;
    case BRLS_KBD_KEY_PERIOD:
        return 0xBE;
    case BRLS_KBD_KEY_WORLD_1: // OEM_102 (> <)
        return 0xE2;
    case BRLS_KBD_KEY_SLASH:
        return 0xBF;
    case BRLS_KBD_KEY_GRAVE_ACCENT:
        return 0xC0;
    case BRLS_KBD_KEY_LEFT_BRACKET:
        return 0xDB;
    case BRLS_KBD_KEY_BACKSLASH:
        return 0xDC;
    case BRLS_KBD_KEY_RIGHT_BRACKET:
        return 0xDD;
    case BRLS_KBD_KEY_APOSTROPHE:
        return 0xDE;
    // case FIND_PROPER_NAME: // OEM_8 (§ !)
    //     return 0xDF;
    case BRLS_KBD_KEY_TAB:
        return 0x09;
    case BRLS_KBD_KEY_CAPS_LOCK:
        return 0x14;
    case BRLS_KBD_KEY_LEFT_SHIFT:
        return 0xA0;
    case BRLS_KBD_KEY_RIGHT_SHIFT:
        return 0xA1;
    case BRLS_KBD_KEY_LEFT_CONTROL:
        return 0xA2;
    case BRLS_KBD_KEY_RIGHT_CONTROL:
        return 0xA3;
    case BRLS_KBD_KEY_LEFT_ALT:
        return 0xA4;
    case BRLS_KBD_KEY_RIGHT_ALT:
        return 0xA5;
    case BRLS_KBD_KEY_ENTER:
        return 0x0D;
    case BRLS_KBD_KEY_LEFT_SUPER:
        return 0x5B;
    case BRLS_KBD_KEY_RIGHT_SUPER:
        return 0x5C;
    case BRLS_KBD_KEY_ESCAPE:
        return 0x1B;
    case BRLS_KBD_KEY_KP_ADD:
        return 0x6B;
    case BRLS_KBD_KEY_KP_DECIMAL:
        return 0x6E;
    case BRLS_KBD_KEY_KP_DIVIDE:
        return 0x6F;
    case BRLS_KBD_KEY_KP_MULTIPLY:
        return 0x6A;
    case BRLS_KBD_KEY_KP_SUBTRACT:
        return 0x6D;
    case BRLS_KBD_KEY_KP_ENTER:
        return 0x0D;
    case BRLS_KBD_KEY_NUM_LOCK:
        return 0x90;
    case BRLS_KBD_KEY_SCROLL_LOCK:
        return 0x91;
    case BRLS_KBD_KEY_PAGE_UP:
        return 0x21;
    case BRLS_KBD_KEY_PAGE_DOWN:
        return 0x22;
    case BRLS_KBD_KEY_END:
        return 0x23;
    case BRLS_KBD_KEY_HOME:
        return 0x24;
    case BRLS_KBD_KEY_LEFT:
        return 0x25;
    case BRLS_KBD_KEY_UP:
        return 0x26;
    case BRLS_KBD_KEY_RIGHT:
        return 0x27;
    case BRLS_KBD_KEY_DOWN:
        return 0x28;
    case BRLS_KBD_KEY_PRINT_SCREEN:
        return 0x2C;
    case BRLS_KBD_KEY_PAUSE:
        return 0x13;
    case BRLS_KBD_KEY_MENU:
        return 0x5D;
    case BRLS_KBD_KEY_INSERT:
        return 0x2D;
    case BRLS_KBD_KEY_DELETE:
        return 0x2E;

    default:
        // Space, digits and letters share their codes with the virtual
        // keys. Anything else has no key on the host, so it isn't sent.
        if (key == BRLS_KBD_KEY_SPACE ||
            (BRLS_KBD_KEY_0 <= key && key <= BRLS_KBD_KEY_9) ||
            (BRLS_KBD_KEY_A <= key && key <= BRLS_KBD_KEY_Z))
            return key;
        return 0;
    }
}
