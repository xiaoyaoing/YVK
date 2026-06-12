#pragma once

#include "engine/Gui/InputEvent.h"
#include <cstdint>

class WindowEventHandler
{
public:
    virtual ~WindowEventHandler() = default;

    virtual void inputEvent(const InputEvent& inputEvent)  = 0;
    virtual void setFocused(bool focused)                  = 0;
    virtual void onResize(uint32_t width, uint32_t height) = 0;
};
