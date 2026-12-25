#pragma once

#include <QElapsedTimer>
#include <QObject>
#include <QString>
#include <QTimer>

#include <functional>

namespace Perf {

const qint64 kSlowFeedMs = 50;
const qint64 kSlowPaintMs = 50;
const qint64 kSlowSearchMs = 100;
const qint64 kSlowUiLagMs = 200;

struct Snapshot {
	quint64 feeds = 0;
	quint64 feedBytes = 0;
	quint64 feedTotalNs = 0;
	quint64 feedMaxNs = 0;
	quint64 paints = 0;
	quint64 paintTotalNs = 0;
	quint64 paintMaxNs = 0;
	quint64 searches = 0;
	quint64 searchTotalNs = 0;
	quint64 searchMaxNs = 0;
	quint64 slowOps = 0;
};

void markProcessStart();
qint64 uptimeMs();

void recordFeed(int bytes, qint64 elapsedNs);
void recordPaint(qint64 elapsedNs);
void recordSearch(qint64 elapsedNs, int matches);
void recordSlowOp();

// Atomically reads the interval counters and resets them to zero.
Snapshot takeIntervalSnapshot();

double processMemoryMb();
double peakProcessMemoryMb();

} // namespace Perf

// Periodically logs a heartbeat line (event-loop lag, feed/paint/search timings,
// memory, session counts) and a cumulative shutdown summary on stop().
class PerformanceMonitor : public QObject {
	Q_OBJECT
public:
	explicit PerformanceMonitor(std::function<QString()> sessionSummary = std::function<QString()>(),
								QObject *parent = nullptr);
	~PerformanceMonitor() override;

	void start(int heartbeatIntervalMs = 5000, int tickIntervalMs = 100);
	void stop();
	bool isRunning() const { return m_running; }
	int heartbeatIntervalMs() const { return m_heartbeatIntervalMs; }

signals:
	void heartbeat(const QString &summary);

private slots:
	void onHeartbeat();
	void onTick();

private:
	void reportHeartbeat(bool finalReport);

	std::function<QString()> m_sessionSummary;
	QTimer m_heartbeatTimer;
	QTimer m_tickTimer;
	QElapsedTimer m_tickClock;
	int m_heartbeatIntervalMs = 5000;
	int m_tickIntervalMs = 100;
	bool m_running = false;

	// Interval accumulators (reset on every report).
	quint64 m_intervalTicks = 0;
	quint64 m_intervalLagEvents = 0;
	qint64 m_intervalLagTotalMs = 0;
	qint64 m_intervalLagMaxMs = 0;

	// Cumulative totals since start().
	quint64 m_heartbeats = 0;
	quint64 m_totalFeeds = 0;
	quint64 m_totalFeedBytes = 0;
	quint64 m_totalFeedNs = 0;
	quint64 m_maxFeedNs = 0;
	quint64 m_totalPaints = 0;
	quint64 m_totalPaintNs = 0;
	quint64 m_maxPaintNs = 0;
	quint64 m_totalSearches = 0;
	quint64 m_totalSearchNs = 0;
	quint64 m_maxSearchNs = 0;
	quint64 m_totalSlowOps = 0;
	quint64 m_totalTicks = 0;
	quint64 m_totalLagEvents = 0;
	qint64 m_totalLagMs = 0;
	qint64 m_maxLagMs = 0;
};
