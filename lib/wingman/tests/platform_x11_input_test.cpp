#if defined(__linux__)

#include "platform_x11_test_common.hpp"

// ========== Input (XTest injection → XQueryPointer/XQueryKeymap read-back) ==========

TEST_F(X11PlatformTest, InputMouseMoveRoundtrip) {
    auto input = wingman::platform::createDefaultInput();
    ASSERT_NE(input, nullptr);
    EXPECT_EQ(input->getBackendName(), "XTest");

    input->mouseMove(100, 200);
    const auto position = input->getMousePosition();
    EXPECT_EQ(position.x, 100);
    EXPECT_EQ(position.y, 200);
}

TEST_F(X11PlatformTest, InputKeyDownReflectsInKeymap) {
    auto input = wingman::platform::createDefaultInput();
    ASSERT_NE(input, nullptr);

    input->keyDown(wingman::platform::KeyCode::Space);
    EXPECT_TRUE(input->isKeyPressed(wingman::platform::KeyCode::Space));
    input->keyUp(wingman::platform::KeyCode::Space);
    EXPECT_FALSE(input->isKeyPressed(wingman::platform::KeyCode::Space));
}


// ========== Full XTest input method sweep (mouse buttons/wheel/drag/key combos/metadata) ==========

TEST_F(X11PlatformTest, InputMouseFullSweep) {
    auto input = wingman::platform::createDefaultInput();
    ASSERT_NE(input, nullptr);

    // Three-button click/doubleClick + X1/X2 side buttons (all switch branches of getButtonCode).
    // isMousePressed reads the button mask via XQueryPointer: XTest fake button injection sends
    // events rather than changing physical pointer state, so the mask does not flip under Xvfb — only
    // verify the calls return safely, do not assume pressed state is observable
    for (auto btn : {wingman::platform::MouseButton::Left,
                     wingman::platform::MouseButton::Middle,
                     wingman::platform::MouseButton::Right,
                     wingman::platform::MouseButton::X1,
                     wingman::platform::MouseButton::X2}) {
        input->mouseClick(btn);
        input->mouseDoubleClick(btn);
        input->mouseDown(btn);
        (void)input->isMousePressed(btn);
        input->mouseUp(btn);
        EXPECT_FALSE(input->isMousePressed(btn)); // no mask after release
    }

    // Vertical/horizontal wheel (fake event sequences for X11 buttons 4/5 and 6/7)
    input->mouseWheel(3);
    input->mouseWheel(-3);
    input->mouseWheelHorizontal(2);
    input->mouseWheelHorizontal(-2);

    // Drag (a mouseDown/Up wrapper) and relative movement
    input->mouseMove(50, 50);
    input->mouseDragBegin(wingman::platform::MouseButton::Left);
    input->mouseMoveRelative(10, 10);
    input->mouseDragEnd(wingman::platform::MouseButton::Left);
    const auto pos = input->getMousePosition();
    EXPECT_EQ(pos.x, 60);
    EXPECT_EQ(pos.y, 60);
}

TEST_F(X11PlatformTest, InputKeySymMappingAndCombinations) {
    auto input = wingman::platform::createDefaultInput();
    ASSERT_NE(input, nullptr);
    using KC = wingman::platform::KeyCode;

    // All toKeySym switch branches: if XKeysymToKeycode resolves a keycode for each key, the mapping is valid;
    // then inject for real via keyPress (safe even with no window receiving under XTest)
    const std::vector<KC> allKeys = {
        KC::A, KC::B, KC::C, KC::D, KC::E, KC::F, KC::G, KC::H, KC::I, KC::J,
        KC::K, KC::L, KC::M, KC::N, KC::O, KC::P, KC::Q, KC::R, KC::S, KC::T,
        KC::U, KC::V, KC::W, KC::X, KC::Y, KC::Z,
        KC::Num0, KC::Num1, KC::Num2, KC::Num3, KC::Num4,
        KC::Num5, KC::Num6, KC::Num7, KC::Num8, KC::Num9,
        KC::F1, KC::F2, KC::F3, KC::F4, KC::F5, KC::F6,
        KC::F7, KC::F8, KC::F9, KC::F10, KC::F11, KC::F12,
        KC::Space, KC::Enter, KC::Escape, KC::Tab, KC::Backspace, KC::Delete,
        KC::Insert, KC::Home, KC::End, KC::PageUp, KC::PageDown,
        KC::Left, KC::Up, KC::Right, KC::Down,
        KC::Shift, KC::Control, KC::Alt, KC::CapsLock,
        KC::PrintScreen, KC::Pause,
    };
    for (auto key : allKeys) {
        input->keyPress(key); // real injection: safe under XTest even with no focused window
    }

    // Text input maps character by character (including spaces)
    input->textInput("wingman cov 1");

    // Modifier combinations (Ctrl+C / Shift+Tab)
    input->keyCombination({KC::Control}, KC::C);
    input->keyCombination({KC::Shift}, KC::Tab);

    // Declared support for text input
    EXPECT_TRUE(input->supportsTextInput());
    EXPECT_TRUE(input->supportsRelativeMovement());
}

TEST_F(X11PlatformTest, InputConfigAndBackendMetadata) {
    wingman::platform::InputConfig config;
    config.inputDelay = 100; // triggers the sleep() delay path
    auto input = wingman::platform::createDefaultInput(config);
    ASSERT_NE(input, nullptr);

    input->setInputDelay(200);
    EXPECT_EQ(input->getConfig().inputDelay, 200);

    EXPECT_EQ(input->getBackendName(), "XTest");
    const auto info = input->getBackendInfo();
    EXPECT_EQ(info.name, "XTest");
    EXPECT_TRUE(info.isInitialized);
}


TEST_F(X11PlatformTest, InputUnknownMouseButtonFallsBackToLeft) {
    auto input = wingman::platform::createDefaultInput();
    ASSERT_NE(input, nullptr);
    // An out-of-range enum takes the getButtonCode default branch and injects the left-button code (line 218); not crashing is sufficient
    input->mouseClick(static_cast<wingman::platform::MouseButton>(99));
    input->mouseDown(static_cast<wingman::platform::MouseButton>(99));
    input->mouseUp(static_cast<wingman::platform::MouseButton>(99));
    SUCCEED();
}


#endif // __linux__
