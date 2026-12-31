// The idle deadline applies only while all windows are hidden. A busy
// session remembers a trim request until it is safe to release the engine.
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
    // Remember an expired deadline while downloads or installers finish.
    void setBusy(bool busy);
    bool canTrim() const { return allHidden() && m_due && !m_busy; }

    bool trimPending() const { return m_timer.isActive(); }

public Q_SLOTS:
    // From the memory monitor (GMemoryMonitor low-memory-warning).
    void memoryPressure() { requestTrim(); }

Q_SIGNALS:
    void trimRequested();

private:
    void requestTrim();
    void reschedule();
    bool allHidden() const { return m_visibleWindows == 0 && m_hasHiddenPage; }

    bool m_due = false;
    bool m_busy = false;
    bool m_resident = false;
    qint64 m_idleTrimMs = 5 * 60 * 1000;
    int m_visibleWindows = 0;
    bool m_hasHiddenPage = false;
    QTimer m_timer;
};

} // namespace omaweb
