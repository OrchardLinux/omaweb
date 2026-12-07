#include "residentpolicy.h"

#include <limits>

namespace omaweb {

ResidentPolicy::ResidentPolicy(QObject *parent)
    : QObject(parent)
{
    m_timer.setSingleShot(true);
    m_timer.setTimerType(Qt::VeryCoarseTimer);
    connect(&m_timer, &QTimer::timeout, this, [this] {
        if (allHidden())
            Q_EMIT trimRequested();
    });
}

void ResidentPolicy::setIdleTrimMs(qint64 ms)
{
    m_idleTrimMs = qMax<qint64>(0, ms);
    reschedule();
}

void ResidentPolicy::setVisibleWindows(int count)
{
    m_visibleWindows = qMax(0, count);
    reschedule();
}

void ResidentPolicy::setHasHiddenPage(bool hasPage)
{
    m_hasHiddenPage = hasPage;
    reschedule();
}

void ResidentPolicy::memoryPressure()
{
    if (!allHidden())
        return;
    m_timer.stop();
    Q_EMIT trimRequested();
}

void ResidentPolicy::reschedule()
{
    if (!allHidden() || m_idleTrimMs <= 0) {
        m_timer.stop();
        return;
    }
    if (m_timer.isActive())
        return;
    // QTimer takes int milliseconds; very long periods use VeryCoarseTimer's
    // second resolution anyway.
    const qint64 ms = qMin<qint64>(m_idleTrimMs, std::numeric_limits<int>::max());
    m_timer.start(int(qMax<qint64>(1, ms)));
}

} // namespace omaweb
