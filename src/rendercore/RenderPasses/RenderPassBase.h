#pragma once
#include <Common/Log.h>
#include "Core/PipelineLayout.h"
#include "Scene/SgImage.h"

class View;
class RenderGraph;
class PassBase
{
public:
    virtual void render(RenderGraph& rg) = 0;
    virtual void init() {}
    virtual void updateGui() {}
    virtual void update() {}
    virtual ~PassBase() = default;

    void setView(View* ptr) { mView = ptr; }

protected:
    View& requireView() const
    {
        if (!mView)
        {
            LOGE("Pass requires View but none was set");
        }
        return *mView;
    }

    View* mView{nullptr};
};
