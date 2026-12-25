#include "PerformanceMonitor.h"

#include "Logging.h"

#include <QStringList>

#include <atomic>
#include <utility>

#ifdef Q_OS_WIN
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#endif

namespace {

const qint64 kNsPerMs = 1000000LL;

struct Counters {
	std::atomic<quint64> feeds;
	std::atomic<quint64> feedBytes;
	std::atomic<quint64> feedTotalNs;
	std::atomic<quint64> feedMaxNs;
	std::atomic<quint64> paints;
	std::atomic<quint64> paintTotalNs;
	std::atomic<quint64> paintMaxNs;
	std::atomic<quint64> searches;
	std::atomic<quint64> searchTotalNs;
	std::atomic<quint64> searchMaxNs;
	std::atomic<quint64> slowOps;

	Counters()
		: feeds(0)
		, feedBytes(0)
		, feedTotalNs(0)
		, feedMaxNs(0)
		, paints(0)
		, paintTotalNs(0)
		, paintMaxNs(0)
		, searches(0)
		, searchTotalNs(0)
		, searchMaxNs(0)
		, slowOps(0)
	{
	}
};

Counters &counters()
{
	static Counters c;
	return c;
}

void updateMax(std::atomic<quint64> &target, quint64 value)
{
	quint64 current = target.load(std::memory_order_relaxed);
	while (value > current
		   && !target.compare_exchange_weak(current, value, std::memory_order_relaxed)) {
	}
}

qint64 clampNs(qint64 ns)
{
	return ns < 0 ? 0 : ns;
}

void processMemoryInfo(double *currentMb, double *peakMb)
{
	if (currentMb)
		*currentMb = 0.0;
	if (peakMb)
		*peakMb = 0.0;
#ifdef Q_OS_WIN
	PROCESS_MEMORY_COUNTERS pmc;
	ZeroMemory(&pmc, sizeof(pmc));
	pmc.cb = sizeof(pmc);
	if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) {
		const double mb = 1024.0 * 1024.0;
		if (currentMb)
			*currentMb = static_cast<double>(pmc.WorkingSetSize) / mb;
		if (peakMb)
			*peakMb = static_cast<double>(pmc.PeakWorkingSetSize) / mb;
	}
#endif
}

QString formatMs(quint64 ns)
{
	return QString::number(static_cast<double>(ns) / 1000000.0, 'f', 2);
}

QString formatDouble(double value)
{
	return QString::number(value, 'f', 1);
}

} // namespace

void Perf::markProcessStart()
{
	Log::markProcessStart();
}

qint64 Perf::uptimeMs()
{
	return Log::uptimeMs();
}

void Perf::recordFeed(int bytes, qint64 elapsedNs)
{
	elapsedNs = clampNs(elapsedNs);
	if (bytes < 0)
		bytes = 0;
	Counters &c = counters();
	c.feeds.fetch_add(1, std::memory_order_relaxed);
	c.feedBytes.fetch_add(static_cast<quint64>(bytes), std::memory_order_relaxed);
	c.feedTotalNs.fetch_add(static_cast<quint64>(elapsedNs), std::memory_order_relaxed);
	updateMax(c.feedMaxNs, static_cast<quint64>(elapsedNs));
	if (elapsedNs >= kSlowFeedMs * kNsPerMs) {
		c.slowOps.fetch_add(1, std::memory_order_relaxed);
		qWarning(lcPerf()).noquote()
			<< QStringLiteral("slow terminal feed: %1 bytes took %2 ms (threshold %3 ms)")
				.arg(bytes)
				.arg(formatMs(static_cast<quint64>(elapsedNs)))
				.arg(kSlowFeedMs);
	}
}

void Perf::recordPaint(qint64 elapsedNs)
{
	elapsedNs = clampNs(elapsedNs);
	Counters &c = counters();
	c.paints.fetch_add(1, std::memory_order_relaxed);
	c.paintTotalNs.fetch_add(static_cast<quint64>(elapsedNs), std::memory_order_relaxed);
	updateMax(c.paintMaxNs, static_cast<quint64>(elapsedNs));
	if (elapsedNs >= kSlowPaintMs * kNsPerMs) {
		c.slowOps.fetch_add(1, std::memory_order_relaxed);
		qWarning(lcPerf()).noquote()
			<< QStringLiteral("slow terminal paint: %1 ms (threshold %2 ms)")
				.arg(formatMs(static_cast<quint64>(elapsedNs)))
				.arg(kSlowPaintMs);
	}
}

void Perf::recordSearch(qint64 elapsedNs, int matches)
{
	elapsedNs = clampNs(elapsedNs);
	Counters &c = counters();
	c.searches.fetch_add(1, std::memory_order_relaxed);
	c.searchTotalNs.fetch_add(static_cast<quint64>(elapsedNs), std::memory_order_relaxed);
	updateMax(c.searchMaxNs, static_cast<quint64>(elapsedNs));
	if (elapsedNs >= kSlowSearchMs * kNsPerMs) {
		c.slowOps.fetch_add(1, std::memory_order_relaxed);
		qWarning(lcPerf()).noquote()
			<< QStringLiteral("slow terminal search: %1 ms, %2 matches (threshold %3 ms)")
				.arg(formatMs(static_cast<quint64>(elapsedNs)))
				.arg(matches)
				.arg(kSlowSearchMs);
	}
}

void Perf::recordSlowOp()
{
	counters().slowOps.fetch_add(1, std::memory_order_relaxed);
}

Perf::Snapshot Perf::takeIntervalSnapshot()
{
	Counters &c = counters();
	Snapshot s;
	s.feeds = c.feeds.exchange(0);
	s.feedBytes = c.feedBytes.exchange(0);
	s.feedTotalNs = c.feedTotalNs.exchange(0);
	s.feedMaxNs = c.feedMaxNs.exchange(0);
	s.paints = c.paints.exchange(0);
	s.paintTotalNs = c.paintTotalNs.exchange(0);
	s.paintMaxNs = c.paintMaxNs.exchange(0);
	s.searches = c.searches.exchange(0);
	s.searchTotalNs = c.searchTotalNs.exchange(0);
	s.searchMaxNs = c.searchMaxNs.exchange(0);
	s.slowOps = c.slowOps.exchange(0);
	return s;
}

double Perf::processMemoryMb()
{
	double current = 0.0;
	processMemoryInfo(&current, nullptr);
	return current;
}

double Perf::peakProcessMemoryMb()
{
	double peak = 0.0;
	processMemoryInfo(nullptr, &peak);
	return peak;
}

PerformanceMonitor::PerformanceMonitor(std::function<QString()> sessionSummary, QObject *parent)
	: QObject(parent)
	, m_sessionSummary(std::move(sessionSummary))
{
	m_heartbeatTimer.setSingleShot(false);
	connect(&m_heartbeatTimer, &QTimer::timeout, this, &PerformanceMonitor::onHeartbeat);
	m_tickTimer.setSingleShot(false);
	m_tickTimer.setTimerType(Qt::PreciseTimer);
	connect(&m_tickTimer, &QTimer::timeout, this, &PerformanceMonitor::onTick);
}

PerformanceMonitor::~PerformanceMonitor()
{
	stop();
}

void PerformanceMonitor::start(int heartbeatIntervalMs, int tickIntervalMs)
{
	if (m_running)
		stop();

	m_heartbeatIntervalMs = qMax(50, heartbeatIntervalMs);
	m_tickIntervalMs = qMax(20, tickIntervalMs);
	m_intervalTicks = 0;
	m_intervalLagEvents = 0;
	m_intervalLagTotalMs = 0;
	m_intervalLagMaxMs = 0;
	m_heartbeats = 0;
	m_totalFeeds = 0;
	m_totalFeedBytes = 0;
	m_totalFeedNs = 0;
	m_maxFeedNs = 0;
	m_totalPaints = 0;
	m_totalPaintNs = 0;
	m_maxPaintNs = 0;
	m_totalSearches = 0;
	m_totalSearchNs = 0;
	m_maxSearchNs = 0;
	m_totalSlowOps = 0;
	m_totalTicks = 0;
	m_totalLagEvents = 0;
	m_totalLagMs = 0;
	m_maxLagMs = 0;

	m_running = true;
	m_tickClock.start();
	m_heartbeatTimer.start(m_heartbeatIntervalMs);
	m_tickTimer.start(m_tickIntervalMs);
	qInfo(lcPerf()).noquote()
		<< QStringLiteral("performance monitor started: heartbeat=%1 ms, uiTick=%2 ms, thresholds feed=%3 ms paint=%4 ms search=%5 ms uiLag=%6 ms")
			.arg(m_heartbeatIntervalMs)
			.arg(m_tickIntervalMs)
			.arg(Perf::kSlowFeedMs)
			.arg(Perf::kSlowPaintMs)
			.arg(Perf::kSlowSearchMs)
			.arg(Perf::kSlowUiLagMs);
}

void PerformanceMonitor::stop()
{
	if (!m_running)
		return;
	m_heartbeatTimer.stop();
	m_tickTimer.stop();
	reportHeartbeat(true);
	m_running = false;
	qInfo(lcPerf()).noquote()
		<< QStringLiteral("performance monitor stopped: uptime=%1s")
			.arg(formatDouble(static_cast<double>(Perf::uptimeMs()) / 1000.0));
}

void PerformanceMonitor::onHeartbeat()
{
	if (!m_running)
		return;
	reportHeartbeat(false);
}

void PerformanceMonitor::onTick()
{
	if (!m_running)
		return;
	const qint64 elapsedMs = m_tickClock.restart();
	qint64 lag = elapsedMs - m_tickIntervalMs;
	if (lag < 0)
		lag = 0;
	++m_intervalTicks;
	m_intervalLagTotalMs += lag;
	if (lag > m_intervalLagMaxMs)
		m_intervalLagMaxMs = lag;
	if (lag >= Perf::kSlowUiLagMs) {
		++m_intervalLagEvents;
		Perf::recordSlowOp();
		qWarning(lcPerf()).noquote()
			<< QStringLiteral("UI event loop lag: %1 ms (expected %2 ms tick, threshold %3 ms)")
				.arg(lag)
				.arg(m_tickIntervalMs)
				.arg(Perf::kSlowUiLagMs);
	}
}

void PerformanceMonitor::reportHeartbeat(bool finalReport)
{
	const Perf::Snapshot interval = Perf::takeIntervalSnapshot();
	const quint64 ticks = m_intervalTicks;
	const quint64 lagEvents = m_intervalLagEvents;
	const qint64 lagTotalMs = m_intervalLagTotalMs;
	const qint64 lagMaxMs = m_intervalLagMaxMs;
	m_intervalTicks = 0;
	m_intervalLagEvents = 0;
	m_intervalLagTotalMs = 0;
	m_intervalLagMaxMs = 0;

	m_totalFeeds += interval.feeds;
	m_totalFeedBytes += interval.feedBytes;
	m_totalFeedNs += interval.feedTotalNs;
	if (interval.feedMaxNs > m_maxFeedNs)
		m_maxFeedNs = interval.feedMaxNs;
	m_totalPaints += interval.paints;
	m_totalPaintNs += interval.paintTotalNs;
	if (interval.paintMaxNs > m_maxPaintNs)
		m_maxPaintNs = interval.paintMaxNs;
	m_totalSearches += interval.searches;
	m_totalSearchNs += interval.searchTotalNs;
	if (interval.searchMaxNs > m_maxSearchNs)
		m_maxSearchNs = interval.searchMaxNs;
	m_totalSlowOps += interval.slowOps;
	m_totalTicks += ticks;
	m_totalLagEvents += lagEvents;
	m_totalLagMs += lagTotalMs;
	if (lagMaxMs > m_maxLagMs)
		m_maxLagMs = lagMaxMs;
	++m_heartbeats;

	double rss = 0.0;
	double peak = 0.0;
	processMemoryInfo(&rss, &peak);
	const double intervalLagAvg = ticks > 0 ? static_cast<double>(lagTotalMs) / static_cast<double>(ticks) : 0.0;
	const double totalLagAvg = m_totalTicks > 0 ? static_cast<double>(m_totalLagMs) / static_cast<double>(m_totalTicks) : 0.0;
	const double avgFeed = interval.feeds > 0 ? static_cast<double>(interval.feedTotalNs) / static_cast<double>(interval.feeds) : 0.0;
	const double avgPaint = interval.paints > 0 ? static_cast<double>(interval.paintTotalNs) / static_cast<double>(interval.paints) : 0.0;
	const double avgSearch = interval.searches > 0 ? static_cast<double>(interval.searchTotalNs) / static_cast<double>(interval.searches) : 0.0;

	QStringList parts;
	parts << (finalReport ? QStringLiteral("shutdown summary #%1") : QStringLiteral("heartbeat #%1")).arg(m_heartbeats);
	parts << QStringLiteral("uptime=%1s").arg(formatDouble(static_cast<double>(Perf::uptimeMs()) / 1000.0));
	parts << QStringLiteral("rss=%1MB").arg(formatDouble(rss));
	parts << QStringLiteral("peakRss=%1MB").arg(formatDouble(peak));
	if (finalReport) {
		parts << QStringLiteral("uiLag(avg=%1ms max=%2ms jank=%3/%4 ticks)")
			.arg(formatDouble(totalLagAvg))
			.arg(m_maxLagMs)
			.arg(m_totalLagEvents)
			.arg(m_totalTicks);
		parts << QStringLiteral("feeds=%1 bytes=%2 maxFeed=%3ms")
			.arg(m_totalFeeds)
			.arg(m_totalFeedBytes)
			.arg(formatMs(m_maxFeedNs));
		parts << QStringLiteral("paints=%1 maxPaint=%2ms")
			.arg(m_totalPaints)
			.arg(formatMs(m_maxPaintNs));
		parts << QStringLiteral("searches=%1 maxSearch=%2ms")
			.arg(m_totalSearches)
			.arg(formatMs(m_maxSearchNs));
		parts << QStringLiteral("slowOps=%1").arg(m_totalSlowOps);
	} else {
		parts << QStringLiteral("uiLag(avg=%1ms max=%2ms jank=%3/%4 ticks)")
			.arg(formatDouble(intervalLagAvg))
			.arg(lagMaxMs)
			.arg(lagEvents)
			.arg(ticks);
		parts << QStringLiteral("feeds=%1 bytes=%2 avgFeed=%3ms maxFeed=%4ms")
			.arg(interval.feeds)
			.arg(interval.feedBytes)
			.arg(formatMs(static_cast<quint64>(avgFeed)))
			.arg(formatMs(interval.feedMaxNs));
		parts << QStringLiteral("paints=%1 avgPaint=%2ms maxPaint=%3ms")
			.arg(interval.paints)
			.arg(formatMs(static_cast<quint64>(avgPaint)))
			.arg(formatMs(interval.paintMaxNs));
		parts << QStringLiteral("searches=%1 avgSearch=%2ms maxSearch=%3ms")
			.arg(interval.searches)
			.arg(formatMs(static_cast<quint64>(avgSearch)))
			.arg(formatMs(interval.searchMaxNs));
		parts << QStringLiteral("slowOps=%1").arg(interval.slowOps);
	}
	if (m_sessionSummary) {
		const QString sessions = m_sessionSummary();
		if (!sessions.isEmpty())
			parts << QStringLiteral("sessions=%1").arg(sessions);
	}
	const QString summary = parts.join(QLatin1Char(' '));
	qInfo(lcPerf()).noquote() << summary;
	emit heartbeat(summary);
}
