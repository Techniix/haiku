/*
 * Copyright 2026, Techniix.
 * Distributed under the terms of the MIT License.
 */

/*!	In-guest measurement for the desktop performance gate (batch 21, M-15
	item 4; roadmap F-61): how much the idle desktop costs, and how quickly
	app_server answers a program while the system is busy.

	It prints numbers as CE-METRIC lines; tools/renga/renga-perf-compare
	compares them between two runs (a desktop PR against its base). The
	checks below only say that the numbers were measured and are sane: a
	run is not failed for being slow, the comparison decides that.

	Phases, after the desktop is up (Deskbar and Tracker running) and has
	been quiet for a moment:
	  1. idle, 30 s: CPU of the whole system (all CPUs' active time) and
	     of the desktop's processes (app_server, Deskbar, Tracker,
	     input_server, registrar); memory in use, system-wide and theirs;
	  2. latency, idle: a window of this program is moved by a pixel and
	     back (BWindow::MoveBy() then Sync(): a round trip to app_server),
	     and its view is invalidated until app_server asks it to draw
	     (Invalidate() to Draw()), 200 samples each;
	  3. latency under load: the same while busy threads (two per CPU, at
	     normal priority) and a disk writer run, as in the BeOS demo
	     (F-61).

	  desktop_perf.ready      Deskbar and Tracker run (the desktop is up)
	  desktop_perf.idle       the idle phase was measured; idle CPU under
	                          25% (a sanity bound, not the gate)
	  desktop_perf.memory     memory in use was measured
	  desktop_perf.latency    all samples arrived; p95 under load below
	                          1 s (a sanity bound, not the gate)

	QEMU numbers compare two runs in the same setup; they are not hardware
	numbers.
*/


#include <algorithm>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <vector>

#include <Application.h>
#include <OS.h>
#include <Roster.h>
#include <String.h>
#include <View.h>
#include <Window.h>


#define SUITE "desktop_perf"

static const bigtime_t kIdleTime = 30000000;		// 30 s
static const bigtime_t kQuietWait = 60000000;	// at most 60 s
static const int kSamples = 200;

static int sFailures = 0;


static void
report(const char* name, bool pass, const char* format, ...)
{
	char detail[1024];
	va_list args;
	va_start(args, format);
	vsnprintf(detail, sizeof(detail), format, args);
	va_end(args);
	printf("CE-TEST %s.%s %s %s\n", SUITE, name, pass ? "PASS" : "FAIL",
		detail);
	fflush(stdout);
	if (!pass)
		sFailures++;
}


static void
metric(const char* name, double value, const char* unit)
{
	printf("CE-METRIC %s.%s %.3f %s\n", SUITE, name, value, unit);
	fflush(stdout);
}


// #pragma mark - CPU and memory


static const char* kDesktopTeams[] = {
	"app_server", "Deskbar", "Tracker", "input_server", "registrar"
};
static const int kDesktopTeamCount
	= sizeof(kDesktopTeams) / sizeof(kDesktopTeams[0]);


//! The team whose program's file name is \a name, or -1.
static team_id
find_team(const char* name)
{
	int32 cookie = 0;
	team_info info;
	while (get_next_team_info(&cookie, &info) == B_OK) {
		// args: the program's path and its arguments
		char program[sizeof(info.args)];
		strlcpy(program, info.args, sizeof(program));
		char* space = strchr(program, ' ');
		if (space != NULL)
			*space = '\0';
		const char* base = strrchr(program, '/');
		base = base != NULL ? base + 1 : program;
		if (strcmp(base, name) == 0)
			return info.team;
	}
	return -1;
}


static bigtime_t
team_cpu(team_id team)
{
	team_usage_info usage;
	if (team < 0 || get_team_usage_info(team, B_TEAM_USAGE_SELF, &usage)
			!= B_OK)
		return 0;
	return usage.user_time + usage.kernel_time;
}


//! Memory a team's areas hold in RAM, in bytes.
static uint64
team_memory(team_id team)
{
	uint64 total = 0;
	ssize_t cookie = 0;
	area_info info;
	while (team >= 0 && get_next_area_info(team, &cookie, &info) == B_OK)
		total += info.ram_size;
	return total;
}


//! All CPUs' active time together, and the CPU count.
static bigtime_t
system_active(uint32* _count)
{
	system_info info;
	get_system_info(&info);
	std::vector<cpu_info> cpus(info.cpu_count);
	get_cpu_info(0, info.cpu_count, cpus.data());
	bigtime_t active = 0;
	for (uint32 i = 0; i < info.cpu_count; i++)
		active += cpus[i].active_time;
	if (_count != NULL)
		*_count = info.cpu_count;
	return active;
}


//! System CPU use in percent over \a interval.
static double
cpu_percent(bigtime_t interval)
{
	uint32 count;
	bigtime_t start = system_active(&count);
	bigtime_t startTime = system_time();
	snooze(interval);
	bigtime_t active = system_active(NULL) - start;
	bigtime_t elapsed = system_time() - startTime;
	return 100.0 * active / ((double)elapsed * count);
}


// #pragma mark - latency


class ProbeView : public BView {
public:
	ProbeView(BRect frame)
		:
		BView(frame, "probe", B_FOLLOW_ALL, B_WILL_DRAW),
		fDrawn(create_sem(0, "probe drawn")),
		fWaiting(false)
	{
	}

	~ProbeView()
	{
		delete_sem(fDrawn);
	}

	virtual void Draw(BRect)
	{
		SetHighColor(fToggle ? 40 : 200, 120, 160);
		FillRect(Bounds());
		if (fWaiting) {
			fWaiting = false;
			release_sem(fDrawn);
		}
	}

	//! Called with the window locked.
	void Request()
	{
		fToggle = !fToggle;
		fWaiting = true;
		Invalidate();
	}

	status_t WaitDrawn()
	{
		return acquire_sem_etc(fDrawn, 1, B_RELATIVE_TIMEOUT, 5000000);
	}

private:
	sem_id	fDrawn;
	bool	fWaiting;
	bool	fToggle = false;
};


struct Latency {
	double	p50;
	double	p95;
	int		count;
};


static Latency
summarise(std::vector<bigtime_t>& samples)
{
	Latency result = { 0, 0, (int)samples.size() };
	if (samples.empty())
		return result;
	std::sort(samples.begin(), samples.end());
	result.p50 = samples[samples.size() / 2] / 1000.0;
	result.p95 = samples[std::min(samples.size() - 1,
		samples.size() * 95 / 100)] / 1000.0;
	return result;
}


static void
measure(BWindow* window, ProbeView* view, Latency& move, Latency& draw)
{
	std::vector<bigtime_t> moves, draws;
	for (int i = 0; i < kSamples; i++) {
		if (!window->Lock())
			break;
		bigtime_t start = system_time();
		window->MoveBy(i % 2 == 0 ? 1 : -1, 0);
		window->Sync();
		moves.push_back(system_time() - start);

		start = system_time();
		view->Request();
		window->Unlock();
		if (view->WaitDrawn() == B_OK)
			draws.push_back(system_time() - start);
		snooze(5000);
	}
	move = summarise(moves);
	draw = summarise(draws);
}


static volatile bool sStopLoad = false;


static status_t
busy_thread(void*)
{
	volatile uint64 value = 1;
	while (!sStopLoad) {
		for (int i = 0; i < 100000; i++)
			value = value * 6364136223846793005ULL + 1442695040888963407ULL;
	}
	return B_OK;
}


static status_t
disk_thread(void*)
{
	const char* path = "/boot/home/desktop_perf_load.tmp";
	static char buffer[1024 * 1024];
	memset(buffer, 0x5a, sizeof(buffer));
	while (!sStopLoad) {
		FILE* file = fopen(path, "w");
		if (file == NULL)
			break;
		for (int i = 0; i < 16 && !sStopLoad; i++)
			fwrite(buffer, 1, sizeof(buffer), file);
		fflush(file);
		fsync(fileno(file));
		fclose(file);
	}
	unlink(path);
	return B_OK;
}


// #pragma mark -


int
main()
{
	printf("CE-SUITE %s START\n", SUITE);
	fflush(stdout);

	BApplication app("application/x-vnd.Renga-desktop-perf-test");

	// The renga-* images' first-login phase has no Deskbar and no Tracker:
	// they are started here and quit again at the end, as deskbar_test does.
	bool startedDeskbar = false;
	bool startedTracker = false;
	if (be_roster->IsRunning("application/x-vnd.Haiku-FirstBootPrompt")) {
		if (!be_roster->IsRunning("application/x-vnd.Be-TRAK")) {
			startedTracker = true;
			be_roster->Launch("application/x-vnd.Be-TRAK");
		}
		if (!be_roster->IsRunning("application/x-vnd.Be-TSKB")) {
			startedDeskbar = true;
			be_roster->Launch("application/x-vnd.Be-TSKB");
		}
		printf("CE-INFO desktop_perf: first login; started Deskbar %d, "
			"Tracker %d\n", startedDeskbar, startedTracker);
	}

	// 1. The desktop is up and quiet.
	bigtime_t deadline = system_time() + kQuietWait;
	bool ready = false;
	while (system_time() < deadline) {
		ready = be_roster->IsRunning("application/x-vnd.Be-TSKB")
			&& be_roster->IsRunning("application/x-vnd.Be-TRAK");
		if (ready)
			break;
		snooze(500000);
	}
	report("ready", ready, "Deskbar %s, Tracker %s",
		be_roster->IsRunning("application/x-vnd.Be-TSKB") ? "running"
			: "not running",
		be_roster->IsRunning("application/x-vnd.Be-TRAK") ? "running"
			: "not running");

	// quiet: two seconds under 10% CPU in a row, or give up at the deadline
	double settle = 100;
	bigtime_t quietStart = system_time();
	while (system_time() < deadline) {
		settle = cpu_percent(2000000);
		if (settle < 10)
			break;
	}
	printf("CE-INFO desktop_perf: quiet after %.1f s (last 2 s: %.1f%% "
		"CPU)\n", (system_time() - quietStart) / 1000000.0, settle);

	// 2. Idle.
	team_id teams[kDesktopTeamCount];
	bigtime_t teamStart[kDesktopTeamCount];
	for (int i = 0; i < kDesktopTeamCount; i++) {
		teams[i] = find_team(kDesktopTeams[i]);
		teamStart[i] = team_cpu(teams[i]);
	}
	double idle = cpu_percent(kIdleTime);
	metric("idle_cpu", idle, "%");
	BString perTeam;
	for (int i = 0; i < kDesktopTeamCount; i++) {
		if (teams[i] < 0)
			continue;
		double ms = (team_cpu(teams[i]) - teamStart[i]) / 1000.0;
		char name[64];
		snprintf(name, sizeof(name), "idle_cpu_ms.%s", kDesktopTeams[i]);
		metric(name, ms, "ms");
		perTeam << (perTeam.IsEmpty() ? "" : ", ") << kDesktopTeams[i]
			<< " " << (int)ms << " ms";
	}
	report("idle", idle < 25, "%.2f%% CPU over %d s idle; %s", idle,
		(int)(kIdleTime / 1000000), perTeam.String());

	system_info info;
	get_system_info(&info);
	double usedMiB = info.used_pages * (double)B_PAGE_SIZE / (1024 * 1024);
	metric("memory_used", usedMiB, "MiB");
	double desktopMiB = 0;
	BString teamMemory;
	for (int i = 0; i < kDesktopTeamCount; i++) {
		if (teams[i] < 0)
			continue;
		double mib = team_memory(teams[i]) / (1024.0 * 1024.0);
		desktopMiB += mib;
		char name[64];
		snprintf(name, sizeof(name), "memory.%s", kDesktopTeams[i]);
		metric(name, mib, "MiB");
		teamMemory << (teamMemory.IsEmpty() ? "" : ", ") << kDesktopTeams[i]
			<< " " << (int)(mib + 0.5) << " MiB";
	}
	metric("memory_desktop", desktopMiB, "MiB");
	report("memory", usedMiB > 0 && desktopMiB > 0,
		"%.0f MiB in use; desktop %.0f MiB (%s)", usedMiB, desktopMiB,
		teamMemory.String());

	// 3. Latency, idle and under load.
	BWindow* window = new BWindow(BRect(100, 100, 260, 200), "desktop_perf",
		B_TITLED_WINDOW, B_NOT_ZOOMABLE | B_NOT_RESIZABLE);
	ProbeView* view = new ProbeView(window->Bounds());
	window->AddChild(view);
	window->Show();
	snooze(500000);

	Latency idleMove, idleDraw, loadMove, loadDraw;
	measure(window, view, idleMove, idleDraw);

	uint32 cpus;
	system_active(&cpus);
	std::vector<thread_id> load;
	for (uint32 i = 0; i < cpus * 2; i++) {
		load.push_back(spawn_thread(busy_thread, "busy", B_NORMAL_PRIORITY,
			NULL));
	}
	load.push_back(spawn_thread(disk_thread, "disk", B_NORMAL_PRIORITY,
		NULL));
	for (size_t i = 0; i < load.size(); i++)
		resume_thread(load[i]);
	snooze(1000000);
	measure(window, view, loadMove, loadDraw);
	sStopLoad = true;
	for (size_t i = 0; i < load.size(); i++) {
		status_t status;
		wait_for_thread(load[i], &status);
	}

	window->Lock();
	window->Quit();

	metric("move_ms.idle.p50", idleMove.p50, "ms");
	metric("move_ms.idle.p95", idleMove.p95, "ms");
	metric("draw_ms.idle.p50", idleDraw.p50, "ms");
	metric("draw_ms.idle.p95", idleDraw.p95, "ms");
	metric("move_ms.load.p50", loadMove.p50, "ms");
	metric("move_ms.load.p95", loadMove.p95, "ms");
	metric("draw_ms.load.p50", loadDraw.p50, "ms");
	metric("draw_ms.load.p95", loadDraw.p95, "ms");
	bool complete = idleMove.count == kSamples && idleDraw.count == kSamples
		&& loadMove.count == kSamples && loadDraw.count == kSamples;
	report("latency", complete && loadMove.p95 < 1000 && loadDraw.p95 < 1000,
		"move p50/p95 %.2f/%.2f ms idle, %.2f/%.2f ms under load (%u busy "
		"threads and a disk writer); draw %.2f/%.2f ms idle, %.2f/%.2f ms "
		"under load; samples %d/%d/%d/%d of %d", idleMove.p50, idleMove.p95,
		loadMove.p50, loadMove.p95, cpus * 2, idleDraw.p50, idleDraw.p95,
		loadDraw.p50, loadDraw.p95, idleMove.count, idleDraw.count,
		loadMove.count, loadDraw.count, kSamples);

	if (startedDeskbar)
		BMessenger("application/x-vnd.Be-TSKB").SendMessage(B_QUIT_REQUESTED);
	if (startedTracker)
		BMessenger("application/x-vnd.Be-TRAK").SendMessage(B_QUIT_REQUESTED);
	for (int i = 0; i < 40
			&& ((startedDeskbar
					&& be_roster->IsRunning("application/x-vnd.Be-TSKB"))
				|| (startedTracker
					&& be_roster->IsRunning("application/x-vnd.Be-TRAK")));
			i++) {
		snooze(250000);
	}

	printf("CE-SUITE %s DONE failures=%d\n", SUITE, sFailures);
	return sFailures == 0 ? 0 : 1;
}
