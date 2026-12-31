#include "residentpolicy.h"

#include <limits>

namespace omaweb {

ResidentPolicy::ResidentPolicy(QObject *parent)
    : QObject(parent)
{
    m_timer.setSingleShot(true);
    m_timer.setTimerType(Qt::VeryCoarseTimer);
    connect(&m_timer, &QTimer::timeout, this, &ResidentPolicy::requestTrim);
}

void ResidentPolicy::setIdleTrimMs(qint64 ms)
{
    m_timer.stop();
    m_due = false;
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

void ResidentPolicy::setBusy(bool busy)
{
    if (m_busy == busy)
        return;
    m_busy = busy;
    if (canTrim())
        Q_EMIT trimRequested();
}

void ResidentPolicy::requestTrim()
{
    if (!allHidden() || m_due)
        return;
    m_timer.stop();
    m_due = true;
    if (canTrim())
        Q_EMIT trimRequested();
}

void ResidentPolicy::reschedule()
{
    if (!allHidden())
        m_due = false;
    if (!allHidden() || m_due || m_idleTrimMs <= 0) {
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
