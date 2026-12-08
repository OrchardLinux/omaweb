// Test hooks only developer builds have (cmake -DOMAWEB_DEVELOPER_BUILD=ON):
// in a release build an OMAWEB_DEV_SWITCH reads as unset, so the defaults
// always apply, and neither the name nor the code behind it is compiled in.
#pragma once

#include <QByteArray>
#include <QtGlobal>

#ifdef OMAWEB_DEVELOPER_BUILD
#define OMAWEB_DEV_SWITCH(name) qgetenv(name)
#else
#define OMAWEB_DEV_SWITCH(name) QByteArray()
#endif

namespace omaweb {

#ifdef OMAWEB_DEVELOPER_BUILD
inline constexpr bool developerBuild = true;
#else
inline constexpr bool developerBuild = false;
#endif

} // namespace omaweb
