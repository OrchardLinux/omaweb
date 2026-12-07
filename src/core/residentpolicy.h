// Stay-warm mode: when every browser window is hidden, the page process is
// stopped after a quiet period (idle trim, 5 minutes by default) or at once
// when the system reports memory pressure. The UI process and the website
// data survive; the next open starts a page process again. This is the
// behaviour of Berkay Kösebay's resident mode (omarchy-a#193).
#pragma once

#include <QObject>
#include <QTimer>

namespace omaweb {

class ResidentPolicy : public QObject
{
    Q_OBJECT
public:
    explicit ResidentPolicy(QObject *parent = nullptr);

    bool resident() const { return m_resident; }
    void setResident(bool resident) { m_resident = resident; }

    // 0 turns the idle trim off.
    void setIdleTrimMs(qint64 ms);
    qint64 idleTrimMs() const { return m_idleTrimMs; }

    // The window manager side tells the policy how many windows are visible
    // and whether a hidden page exists at all.
    void setVisibleWindows(int count);
    void setHasHiddenPage(bool hasPage);

    bool trimPending() const { return m_timer.isActive(); }

public Q_SLOTS:
    // From the memory monitor (GMemoryMonitor low-memory-warning).
    void memoryPressure();

Q_SIGNALS:
    void trimRequested();

private:
    void reschedule();
    bool allHidden() const { return m_visibleWindows == 0 && m_hasHiddenPage; }

    bool m_resident = false;
    qint64 m_idleTrimMs = 5 * 60 * 1000;
    int m_visibleWindows = 0;
    bool m_hasHiddenPage = false;
    QTimer m_timer;
};

} // namespace omaweb
