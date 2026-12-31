// The resident listener needs only Qt Gui and the single-instance socket.
// Qt Quick, QML and WPE live together in the private browser library.
#pragma once

#include "core/options.h"
#include "core/singleinstance.h"

namespace omaweb {

class Browser
{
public:
    virtual ~Browser() = default;
    virtual void dispatch(const Options &options, const QString &token, SingleInstance::Respond respond) = 0;
    virtual void quitAll() = 0;
};

using CreateBrowser = Browser *(*)(const Options &startup);

} // namespace omaweb
