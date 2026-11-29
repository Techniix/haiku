/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	Wi-Fi without a Wi-Fi card (roadmap F-34; QEMU has no wireless device
	model, so this is what can be checked in the harness):

	  wifi.groups_mesh        four access points of one network (a mesh with
	                          2.4 and 5 GHz radios) and one other network:
	                          two entries, the strongest access point's
	                          signal shown, the count of access points
	  wifi.groups_security    the same name with other security is another
	                          network
	  wifi.groups_hidden      networks without a name are never folded
	  wifi.groups_associated  an entry is "joined" when any of its access
	                          points is
	  wifi.groups_each        "Show each access point": every access point
	                          its own entry
	  wifi.option_setting     the option's setting written and read back
	                          (~/config/settings/network_wireless; put back
	                          as it was)
	  wifi.band_mesh          the band preference (net80211
	                          ieee80211_band_preference.h, the code the
	                          driver runs when wpa_supplicant asks to
	                          join) on synthetic scans of one network:
	                          a mesh with a strong 2.4 GHz and a usable
	                          5 GHz access point joins the 5 GHz one
	  wifi.band_weak          a 5 GHz signal below the minimum never beats
	                          a strong 2.4 GHz one; the threshold is
	                          inclusive
	  wifi.band_six           6 GHz above 5 GHz when both are strong enough
	  wifi.band_keep          never a lower band, never another access
	                          point of the same band, and off means off
	  wifi.band_filter        the candidates: same SSID, privacy and RSN
	                          element only, no duplicates, at most 16 with
	                          the chosen one always first
	  wifi.band_backoff       a steered join that did not come up is not
	                          steered to again for 60 s (synthetic failure)
	  wifi.band_roam          no steering back to the access point the link
	                          is on when wpa_supplicant roams away from it;
	                          a pinned join (one chosen access point) is not
	                          steered and leaves the setting alone
	  wifi.band_setting       "Prefer 5 and 6 GHz" and its minimum signal
	                          written and read back with the other
	                          settings kept, and the value net_server gives
	                          the driver (0 when off)
	  wifi.wpa_supplicant     Renga images: the wpa_supplicant package is
	                          installed and the supplicant can be launched
	                          (net_server launches it to join a protected
	                          network; Renga images had none, so joining
	                          failed with "Permission denied")

	The Deskbar network icon (NetworkStatus):

	  wifi.icon_logic         the icon for each kind of link and state:
	                          Wi-Fi bars by signal, the connecting
	                          animation, Wi-Fi off, wired and USB
	                          tethering, the "!" and lock badges, the cross
	                          (NetworkStatusIcon.h)
	  wifi.icon_kind          which interfaces are USB tethering or a VPN,
	                          and the band of a frequency
	  wifi.icons_hvif         every icon in NetworkStatus's resources is
	                          HVIF that draws (NetworkStatusIconsRenga.rdef)
	  wifi.connectivity_reply the internet check's verdict on replies
	                          (204, Mozilla's "success", a portal's redirect
	                          or page) and its URL parsing
	  wifi.connectivity_local the check against a local server: online,
	                          portal, nothing listening; and its settings
	                          read and written (NetworkConnectivity.h)
	  wifi.status_state       "NetworkStatus --state": the harness has no
	                          network card, so the icon is the greyed plug
	                          with the cross, the tooltip says so and the
	                          menu has "Network preferences..."; the check's
	                          switch is followed

	"lkpictl wifi-stats" counters (LinuxKPI lkpi_wifi_counters.h, the code
	the mt7921e driver's LinuxKPI 802.11 layer runs), on synthetic frames:

	  wifi.counters_rx        packets and bytes of the data frames received
	                          from the access point (beacons and null frames
	                          not counted), and only unicast data sets the
	                          receive rate: before, every beacon did, so the
	                          rate read "legacy 1000 kbit/s" on 2.4 GHz
	  wifi.counters_tx        data frames sent, acknowledged and failed, with
	                          their retries; only an acknowledged unicast data
	                          frame sets the transmit rate
	  wifi.counters_only_monitor  a decrypted frame the driver marked for
	                          monitors only (its replay check) is not
	                          passed to the station
	  wifi.key_fallback       a CCMP key moved to software after the card's
	                          set_key failed gets its cipher's setkey run
	                          again, so the AES key schedule exists (it
	                          stayed empty: a dead link)
	  wifi.counters_signal    the signal: none until a frame had one (was
	                          0 dBm), invalid values ignored, a running
	                          average of the frames' signal

	The grouping code is WirelessNetworkGroups.h, the one NetworkStatus and
	the Network preferences use.
*/


#include <Application.h>
#include <Bitmap.h>
#include <File.h>
#include <IconUtils.h>
#include <Messenger.h>
#include <NetworkDevice.h>
#include <Resources.h>
#include <Roster.h>
#include <Volume.h>
#include <VolumeRoster.h>
#include <String.h>

#include <dirent.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <netinet/in.h>
#include <sys/socket.h>

#include <stdint.h>
#include "../../../../src/libs/compat/linuxkpi/haiku/include/lkpi_wifi_counters.h"
#include "../../../../src/libs/compat/linuxkpi/haiku/include/lkpi_key_fallback.h"

#include <NetworkConnectivity.h>
#include <NetworkStatusIcon.h>
#include <WPASupplicant.h>
#include <WirelessNetworkGroups.h>

#include <net80211/ieee80211_band_preference.h>


#define SUITE "wifi"

using BPrivate::wireless_network_group;

static int sFailures = 0;


static void
report(const char* name, bool pass, const char* format, ...)
{
	char detail[256];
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


static wireless_network
network(const char* name, uint8 lastByte, uint8 signal, uint32 authentication)
{
	wireless_network result;
	result.name[0] = '\0';
	result.noise_level = 0;
	result.flags = 0;
	result.cipher = 0;
	result.group_cipher = 0;
	result.key_mode = 0;
	strlcpy(result.name, name, sizeof(result.name));
	uint8 mac[6] = { 0x02, 0x00, 0x5e, 0x10, 0xe9, lastByte };
	result.address.SetToLinkLevel(mac, 6);
	result.signal_strength = signal;
	result.authentication_mode = authentication;
	return result;
}


static void
test_groups()
{
	const uint32 wpa2 = B_NETWORK_AUTHENTICATION_WPA2;
	wireless_network scan[] = {
		network("Home Mesh", 0x3e, 60, wpa2),
		network("Home Mesh", 0x3f, 72, wpa2),
		network("Neighbour", 0x01, 40, wpa2),
		network("Home Mesh", 0x40, 35, wpa2),
		network("Home Mesh", 0x41, 30, wpa2),
	};
	std::set<BNetworkAddress> associated;
	std::vector<wireless_network_group> groups;
	BPrivate::group_wireless_networks(scan, 5, associated, groups);
	bool mesh = groups.size() == 2
		&& strcmp(groups[0].network.name, "Home Mesh") == 0
		&& groups[0].access_points == 4
		&& groups[0].network.signal_strength == 72
		&& groups[0].network.address == scan[1].address
		&& strcmp(groups[1].network.name, "Neighbour") == 0
		&& groups[1].access_points == 1;
	report("groups_mesh", mesh, "%zu entries; first \"%s\" with %d access "
		"points, signal %u (want 2 entries, \"Home Mesh\" x4 at 72)",
		groups.size(), groups.empty() ? "" : groups[0].network.name,
		groups.empty() ? 0 : (int)groups[0].access_points,
		groups.empty() ? 0 : groups[0].network.signal_strength);

	wireless_network security[] = {
		network("Cafe", 0x01, 50, B_NETWORK_AUTHENTICATION_NONE),
		network("Cafe", 0x02, 55, wpa2),
		network("Cafe", 0x03, 45, wpa2),
	};
	BPrivate::group_wireless_networks(security, 3, associated, groups);
	report("groups_security", groups.size() == 2
			&& groups[0].access_points == 1 && groups[1].access_points == 2,
		"%zu entries (want 2: the open \"Cafe\" and the WPA2 one with 2 "
		"access points)", groups.size());

	wireless_network hidden[] = {
		network("", 0x01, 50, wpa2),
		network("", 0x02, 55, wpa2),
		network("Visible", 0x03, 45, wpa2),
	};
	BPrivate::group_wireless_networks(hidden, 3, associated, groups);
	report("groups_hidden", groups.size() == 3, "%zu entries (want 3: hidden "
		"networks are not folded)", groups.size());

	associated.insert(scan[4].address);
	BPrivate::group_wireless_networks(scan, 5, associated, groups);
	report("groups_associated", groups.size() == 2 && groups[0].associated
			&& !groups[1].associated, "joined to the weakest access point: "
		"the mesh entry is %s, the other %s", groups.size() > 0
			&& groups[0].associated ? "marked" : "not marked",
		groups.size() > 1 && groups[1].associated ? "marked" : "not marked");

	BPrivate::ungrouped_wireless_networks(scan, 5, associated, groups);
	report("groups_each", groups.size() == 5 && groups[4].associated
			&& !groups[0].associated, "%zu entries (want 5, the joined one "
		"marked)", groups.size());
}


static int
band_choice(const ieee80211_band_candidate* candidates, int count, int chosen,
	int threshold = IEEE80211_BAND_PREFERENCE_DEFAULT)
{
	return ieee80211_band_prefer(candidates, count, chosen, threshold);
}


static void
test_band()
{
	// wpa_supplicant chose the strongest: the 2.4 GHz radio of the nearest
	// mesh node (index 0)
	const ieee80211_band_candidate mesh[] = {
		{ 2437, -41 }, { 5180, -63 }, { 2462, -58 }, { 5500, -74 },
	};
	int mesh_choice = band_choice(mesh, 4, 0);
	report("band_mesh", mesh_choice == 1, "chose %d (%u MHz, %d dBm), want "
		"1 (5180 MHz, -63 dBm) over the chosen 2437 MHz at -41 dBm",
		mesh_choice, mesh[mesh_choice].freq, mesh[mesh_choice].signal_dbm);

	const ieee80211_band_candidate weak[] = {
		{ 2412, -38 }, { 5745, -78 }, { 5200, -71 },
	};
	const ieee80211_band_candidate edge[] = {
		{ 2412, -38 }, { 5745, -70 },
	};
	int weak_choice = band_choice(weak, 3, 0);
	int edge_choice = band_choice(edge, 2, 0);
	int strict_choice = band_choice(edge, 2, 0, -65);
	report("band_weak", weak_choice == 0 && edge_choice == 1
			&& strict_choice == 0,
		"5 GHz at -78 and -71 dBm against 2.4 GHz at -38: %d (want 0); "
		"-70 dBm at the -70 threshold: %d (want 1); at -65: %d (want 0)",
		weak_choice, edge_choice, strict_choice);

	const ieee80211_band_candidate six[] = {
		{ 2437, -45 }, { 5180, -52 }, { 5955, -66 }, { 6415, -69 },
	};
	const ieee80211_band_candidate six_weak[] = {
		{ 2437, -45 }, { 5180, -52 }, { 5955, -79 },
	};
	int six_choice = band_choice(six, 4, 0);
	int six_weak_choice = band_choice(six_weak, 3, 0);
	report("band_six", six_choice == 2 && six_weak_choice == 1,
		"6 GHz at -66 and -69, 5 GHz at -52: %d (want 2); 6 GHz at -79: %d "
		"(want 1, the 5 GHz one)", six_choice, six_weak_choice);

	const ieee80211_band_candidate lower[] = {
		{ 5180, -72 }, { 2437, -35 },
	};
	const ieee80211_band_candidate same[] = {
		{ 2412, -50 }, { 5180, -69 }, { 5240, -48 },
	};
	const ieee80211_band_candidate same5[] = {
		{ 5180, -69 }, { 5240, -48 },
	};
	int lower_choice = band_choice(lower, 2, 0);
	int same_choice = band_choice(same, 3, 0);
	int same5_choice = band_choice(same5, 2, 0);
	int off_choice = band_choice(mesh, 4, 0, IEEE80211_BAND_PREFERENCE_OFF);
	int bad_choice = band_choice(mesh, 4, -1);
	report("band_keep", lower_choice == 0 && same_choice == 2
			&& same5_choice == 0 && off_choice == 0 && bad_choice == -1,
		"chosen 5 GHz with a stronger 2.4: %d (want 0); two 5 GHz: the "
		"stronger %d (want 2); chosen 5 GHz, another 5 GHz: %d (want 0); "
		"off: %d (want 0); no choice: %d (want -1)", lower_choice,
		same_choice, same5_choice, off_choice, bad_choice);
}


static ieee80211_band_network
band_network(const char* ssid, bool privacy, const unsigned char* rsn)
{
	ieee80211_band_network network;
	network.ssid = (const unsigned char*)ssid;
	network.ssid_len = strlen(ssid);
	network.privacy = privacy;
	network.rsn_ie = rsn;
	network.wpa_ie = NULL;
	return network;
}


static void
band_mac(unsigned char* mac, int last)
{
	static const unsigned char base[6] = { 0x02, 0x00, 0x5e, 0x10, 0xe9, 0 };
	memcpy(mac, base, 6);
	mac[5] = last;
}


static void
test_band_filter()
{
	static const unsigned char rsn[] = { 48, 4, 1, 0, 0x0f, 0xac };
	static const unsigned char rsnCopy[] = { 48, 4, 1, 0, 0x0f, 0xac };
	static const unsigned char rsnOther[] = { 48, 4, 1, 0, 0x0f, 0xad };
	ieee80211_band_network wanted = band_network("Home Mesh", true, rsn);
	ieee80211_band_list list;
	memset(&list, 0, sizeof(list));
	unsigned char mac[6];

	band_mac(mac, 1);
	int chosen = ieee80211_band_add(&list, &wanted, &wanted, mac, 2437, -40);
	ieee80211_band_network same = band_network("Home Mesh", true, rsnCopy);
	ieee80211_band_network otherName = band_network("Home Mesh2", true, rsn);
	ieee80211_band_network otherRsn = band_network("Home Mesh", true, rsnOther);
	ieee80211_band_network noRsn = band_network("Home Mesh", true, NULL);
	ieee80211_band_network open = band_network("Home Mesh", false, rsn);
	band_mac(mac, 2);
	int sameAdded = ieee80211_band_add(&list, &wanted, &same, mac, 5180, -60);
	int duplicate = ieee80211_band_add(&list, &wanted, &same, mac, 5180, -60);
	band_mac(mac, 3);
	int rejected = ieee80211_band_add(&list, &wanted, &otherName, mac, 5180, -50)
		+ ieee80211_band_add(&list, &wanted, &otherRsn, mac, 5180, -50)
		+ ieee80211_band_add(&list, &wanted, &noRsn, mac, 5180, -50)
		+ ieee80211_band_add(&list, &wanted, &open, mac, 5180, -50);
	int added = 0;
	for (int i = 10; i < 40; i++) {
		band_mac(mac, i);
		added += ieee80211_band_add(&list, &wanted, &same, mac, 5500, -55);
	}
	report("band_filter", chosen == 1 && sameAdded == 1 && duplicate == 0
			&& rejected == 0 && list.count == IEEE80211_BAND_MAX_CANDIDATES
			&& added == IEEE80211_BAND_MAX_CANDIDATES - 2
			&& list.candidate[0].freq == 2437,
		"chosen added %d, same network %d, duplicate %d, other name/RSN/no "
		"RSN/open %d (want 1, 1, 0, 0); 30 more: %d added, %d in all (want "
		"%d, %d), first %u MHz (want 2437)", chosen, sameAdded, duplicate,
		rejected, added, list.count, IEEE80211_BAND_MAX_CANDIDATES - 2,
		IEEE80211_BAND_MAX_CANDIDATES, list.candidate[0].freq);
}


static void
test_band_history()
{
	// a mesh: wpa_supplicant chose 2.4 GHz (index 0), 5 GHz usable
	ieee80211_band_list list;
	memset(&list, 0, sizeof(list));
	list.count = 2;
	band_mac(list.mac[0], 1);
	band_mac(list.mac[1], 2);
	list.candidate[0].freq = 2437;
	list.candidate[0].signal_dbm = -40;
	list.candidate[1].freq = 5180;
	list.candidate[1].signal_dbm = -62;
	const int threshold = IEEE80211_BAND_PREFERENCE_DEFAULT;

	ieee80211_band_history history;
	memset(&history, 0, sizeof(history));
	int now = 0x7ffff000;	// wraps during the test
	int first = ieee80211_band_decide(&history, &list, 0, threshold, NULL, now);
	// the join on 5 GHz failed: wpa_supplicant asks again, no link came up
	now += 3000;
	int retry = ieee80211_band_decide(&history, &list, 0, threshold, NULL, now);
	now += 30000;
	int during = ieee80211_band_decide(&history, &list, 0, threshold, NULL,
		now);
	now += 31000;
	int after = ieee80211_band_decide(&history, &list, 0, threshold, NULL, now);
	ieee80211_band_note_joined(&history, list.mac[1]);
	now += 1000;
	int later = ieee80211_band_decide(&history, &list, 0, threshold, NULL, now);
	report("band_backoff", first == 1 && retry == 0 && during == 0
			&& after == 1 && later == 1,
		"first join %d, again after a failure %d, 30 s later %d (want 1, 0, "
		"0); after 61 s %d, after a working join %d (want 1, 1)", first, retry,
		during, after, later);

	// on 5 GHz now; wpa_supplicant roams to the stronger 2.4 GHz one
	memset(&history, 0, sizeof(history));
	int roam = ieee80211_band_decide(&history, &list, 0, threshold,
		list.mac[1], now);
	bool noFailure = !history.steered
		&& !ieee80211_band_failed(&history, list.mac[1], now);
	// a join of one chosen access point, pinned
	ieee80211_band_pin(&history, now);
	int pinned = ieee80211_band_decide(&history, &list, 0, threshold, NULL,
		now + 1000);
	ieee80211_band_note_joined(&history, list.mac[0]);
	int unpinned = ieee80211_band_decide(&history, &list, 0, threshold, NULL,
		now + 2000);
	ieee80211_band_note_joined(&history, list.mac[1]);
	ieee80211_band_pin(&history, now);
	int expired = ieee80211_band_decide(&history, &list, 0, threshold, NULL,
		now + IEEE80211_BAND_PIN_MS + 1);
	report("band_roam", roam == 0 && noFailure && pinned == 0 && unpinned == 1
			&& expired == 1,
		"roam away from the current 5 GHz AP: %d (want 0, stands)%s; pinned "
		"join %d (want 0); after the link came up %d, pin expired %d (want "
		"1, 1)", roam, noFailure ? "" : ", wrongly marked", pinned, unpinned,
		expired);
}


static void
test_band_setting()
{
	BPath path;
	BPrivate::wireless_settings_path(path);
	BString saved;
	bool existed = false;
	FILE* file = fopen(path.Path(), "r");
	if (file != NULL) {
		existed = true;
		char buffer[512];
		size_t length = fread(buffer, 1, sizeof(buffer) - 1, file);
		buffer[length] = '\0';
		saved = buffer;
		fclose(file);
	}

	BPrivate::wireless_settings defaults;
	BPrivate::wireless_default_settings(defaults);
	BPrivate::wireless_settings before;
	BPrivate::read_wireless_settings(before);

	BPrivate::set_wireless_show_access_points(true);
	BPrivate::set_wireless_band_preference(false, -75);
	BPrivate::wireless_settings off;
	BPrivate::read_wireless_settings(off);
	BPrivate::set_wireless_band_preference(true, -65);
	BPrivate::wireless_settings on;
	BPrivate::read_wireless_settings(on);
	BPrivate::set_wireless_band_preference(true, 12);	// refused value
	BPrivate::wireless_settings refused;
	BPrivate::read_wireless_settings(refused);

	if (existed) {
		file = fopen(path.Path(), "w");
		if (file != NULL) {
			fputs(saved.String(), file);
			fclose(file);
		}
	} else
		unlink(path.Path());

	bool good = defaults.prefer_fast_bands
		&& defaults.fast_band_min_signal == -70
		&& !defaults.show_access_points
		&& (existed || (before.prefer_fast_bands
			&& before.fast_band_min_signal == -70))
		&& !off.prefer_fast_bands && off.fast_band_min_signal == -75
		&& off.show_access_points
		&& BPrivate::wireless_band_preference_value(off) == 0
		&& on.prefer_fast_bands && on.fast_band_min_signal == -65
		&& on.show_access_points
		&& BPrivate::wireless_band_preference_value(on) == -65
		&& refused.fast_band_min_signal == -65;
	report("band_setting", good, "default %s at %d dBm; off: %s, %d dBm, "
		"driver value %d, access points still %s; on: %d dBm, driver value "
		"%d; 12 dBm refused: %d (%s)", defaults.prefer_fast_bands ? "on"
			: "off", (int)defaults.fast_band_min_signal,
		off.prefer_fast_bands ? "on" : "off", (int)off.fast_band_min_signal,
		(int)BPrivate::wireless_band_preference_value(off),
		off.show_access_points ? "shown" : "lost",
		(int)on.fast_band_min_signal,
		(int)BPrivate::wireless_band_preference_value(on),
		(int)refused.fast_band_min_signal, path.Path());
}


static void
test_setting()
{
	BPath path;
	BPrivate::wireless_settings_path(path);
	bool existed = access(path.Path(), F_OK) == 0;
	bool before = BPrivate::wireless_show_access_points();
	BPrivate::set_wireless_show_access_points(true);
	bool on = BPrivate::wireless_show_access_points();
	BPrivate::set_wireless_show_access_points(false);
	bool off = BPrivate::wireless_show_access_points();
	if (existed)
		BPrivate::set_wireless_show_access_points(before);
	else
		unlink(path.Path());
	report("option_setting", !existed ? !before && on && !off : on && !off,
		"default %s, on %s, off %s (%s)", before ? "on" : "off",
		on ? "on" : "off", off ? "on" : "off", path.Path());
}


static void
test_supplicant()
{
	// Renga images (the renga-* profiles; boot volume "Renga") carry the
	// nightly packages; the harness's minimum images do not.
	BVolume boot;
	char volumeName[B_FILE_NAME_LENGTH] = "";
	if (BVolumeRoster().GetBootVolume(&boot) != B_OK
		|| boot.GetName(volumeName) != B_OK
		|| strcmp(volumeName, "Renga") != 0) {
		printf("CE-INFO wifi: not a Renga image (boot volume \"%s\"), "
			"wpa_supplicant not expected\n", volumeName);
		return;
	}
	bool package = false;
	DIR* packages = opendir("/boot/system/packages");
	while (packages != NULL) {
		dirent* entry = readdir(packages);
		if (entry == NULL)
			break;
		if (strncmp(entry->d_name, "wpa_supplicant-", 15) == 0)
			package = true;
	}
	if (packages != NULL)
		closedir(packages);
	bool binary = access("/boot/system/bin/wpa_supplicant", X_OK) == 0;
	team_id team = -1;
	status_t status = be_roster->Launch(kWPASupplicantSignature,
		(BMessage*)NULL, &team);
	bool running = false;
	for (int i = 0; i < 50 && (status == B_OK || status == B_ALREADY_RUNNING)
			&& !running; i++) {
		running = BMessenger(kWPASupplicantSignature).IsValid();
		if (!running)
			snooze(100000);
	}
	if (status == B_OK && team >= 0) {
		BMessenger(NULL, team).SendMessage(B_QUIT_REQUESTED);
		snooze(500000);
		kill(team, SIGKILL);
	}
	report("wpa_supplicant", package && binary && running, "package %s, "
		"binary %s, launch %s, %s", package ? "installed" : "missing",
		binary ? "there" : "missing", strerror(status),
		running ? "running" : "not running");
}


//	#pragma mark - the Deskbar network icon


using namespace BPrivate;


static void
test_icon_logic()
{
	struct {
		network_link_kind	kind;
		network_link_state	state;
		int32				signal;
		int32				frame;
		bool				tunnel;
		int32				base;
		int32				badge;
	} cases[] = {
		// Wi-Fi: bars by signal (unknown: full)
		{ NETWORK_LINK_WIRELESS, NETWORK_STATE_CONNECTED, 90, 0, false,
			kNetworkIconWifi0 + 4, kNetworkIconNone },
		{ NETWORK_LINK_WIRELESS, NETWORK_STATE_CONNECTED, 60, 0, false,
			kNetworkIconWifi0 + 3, kNetworkIconNone },
		{ NETWORK_LINK_WIRELESS, NETWORK_STATE_CONNECTED, 30, 0, false,
			kNetworkIconWifi0 + 2, kNetworkIconNone },
		{ NETWORK_LINK_WIRELESS, NETWORK_STATE_CONNECTED, 5, 0, false,
			kNetworkIconWifi0 + 1, kNetworkIconNone },
		{ NETWORK_LINK_WIRELESS, NETWORK_STATE_CONNECTED, 0, 0, false,
			kNetworkIconWifi0, kNetworkIconNone },
		{ NETWORK_LINK_WIRELESS, NETWORK_STATE_CONNECTED, -1, 0, false,
			kNetworkIconWifi0 + 4, kNetworkIconNone },
		// connecting: the bars fill, frame by frame, and start over
		{ NETWORK_LINK_WIRELESS, NETWORK_STATE_CONNECTING, 90, 0, false,
			kNetworkIconWifi0, kNetworkIconNone },
		{ NETWORK_LINK_WIRELESS, NETWORK_STATE_CONNECTING, 90, 3, false,
			kNetworkIconWifi0 + 3, kNetworkIconNone },
		{ NETWORK_LINK_WIRELESS, NETWORK_STATE_CONNECTING, 90, 6, false,
			kNetworkIconWifi0 + 1, kNetworkIconNone },
		// no internet, VPN (no internet wins), disconnected, off
		{ NETWORK_LINK_WIRELESS, NETWORK_STATE_NO_INTERNET, 60, 0, false,
			kNetworkIconWifi0 + 3, kNetworkIconNoInternet },
		{ NETWORK_LINK_WIRELESS, NETWORK_STATE_CONNECTED, 60, 0, true,
			kNetworkIconWifi0 + 3, kNetworkIconLock },
		{ NETWORK_LINK_WIRELESS, NETWORK_STATE_NO_INTERNET, 60, 0, true,
			kNetworkIconWifi0 + 3, kNetworkIconNoInternet },
		{ NETWORK_LINK_WIRELESS, NETWORK_STATE_DISCONNECTED, 60, 0, true,
			kNetworkIconWifi0, kNetworkIconCross },
		{ NETWORK_LINK_WIRELESS, NETWORK_STATE_RADIO_OFF, 60, 0, false,
			kNetworkIconWifiOff, kNetworkIconNone },
		// wired: no bars; connecting blinks
		{ NETWORK_LINK_WIRED, NETWORK_STATE_CONNECTED, 0, 0, false,
			kNetworkIconWired, kNetworkIconNone },
		{ NETWORK_LINK_WIRED, NETWORK_STATE_CONNECTING, 0, 0, false,
			kNetworkIconWiredDim, kNetworkIconNone },
		{ NETWORK_LINK_WIRED, NETWORK_STATE_CONNECTING, 0, 1, false,
			kNetworkIconWired, kNetworkIconNone },
		{ NETWORK_LINK_WIRED, NETWORK_STATE_NO_INTERNET, 0, 0, false,
			kNetworkIconWired, kNetworkIconNoInternet },
		{ NETWORK_LINK_WIRED, NETWORK_STATE_DISCONNECTED, 0, 0, false,
			kNetworkIconWiredDim, kNetworkIconCross },
		{ NETWORK_LINK_WIRED, NETWORK_STATE_CONNECTED, 0, 0, true,
			kNetworkIconWired, kNetworkIconLock },
		// USB tethering
		{ NETWORK_LINK_TETHER, NETWORK_STATE_CONNECTED, 0, 0, false,
			kNetworkIconTether, kNetworkIconNone },
		{ NETWORK_LINK_TETHER, NETWORK_STATE_DISCONNECTED, 0, 0, false,
			kNetworkIconTetherDim, kNetworkIconCross },
		{ NETWORK_LINK_TETHER, NETWORK_STATE_NO_INTERNET, 0, 0, false,
			kNetworkIconTether, kNetworkIconNoInternet },
	};
	int count = sizeof(cases) / sizeof(cases[0]);
	int wrong = 0;
	BString first;
	for (int i = 0; i < count; i++) {
		network_icon icon = network_icon_for(cases[i].kind, cases[i].state,
			cases[i].signal, cases[i].frame, cases[i].tunnel);
		if (icon.base != cases[i].base || icon.badge != cases[i].badge) {
			if (wrong++ == 0) {
				first.SetToFormat("; case %d: %" B_PRId32 "+%" B_PRId32
					", want %" B_PRId32 "+%" B_PRId32, i, icon.base,
					icon.badge, cases[i].base, cases[i].badge);
			}
		}
	}
	report("icon_logic", wrong == 0, "%d of %d cases right%s", count - wrong,
		count, first.String());
}


static void
test_icon_kind()
{
	bool tether = network_link_kind_for("/dev/net/usb_rndis/0", false)
			== NETWORK_LINK_TETHER
		&& network_link_kind_for("/dev/net/usb_ncm/0", false)
			== NETWORK_LINK_TETHER;
	bool wired = network_link_kind_for("/dev/net/usb_ecm/0", false)
			== NETWORK_LINK_WIRED
		&& network_link_kind_for("/dev/net/ipro1000/0", false)
			== NETWORK_LINK_WIRED;
	bool wireless = network_link_kind_for("/dev/net/mt7921e/0", true)
		== NETWORK_LINK_WIRELESS;
	bool tunnel = network_is_tunnel("tun/0") && network_is_tunnel("tap/1")
		&& !network_is_tunnel("/dev/net/virtio/0")
		&& !network_is_tunnel(NULL);
	const char* b24 = network_band_name(2437);
	const char* b5 = network_band_name(5180);
	const char* b6 = network_band_name(5955);
	bool bands = b24 != NULL && strcmp(b24, "2.4 GHz") == 0 && b5 != NULL
		&& strcmp(b5, "5 GHz") == 0 && b6 != NULL && strcmp(b6, "6 GHz") == 0
		&& network_band_name(0) == NULL;
	report("icon_kind", tether && wired && wireless && tunnel && bands,
		"tethering %s, wired %s, Wi-Fi %s, VPN %s, bands %s/%s/%s",
		tether ? "yes" : "no", wired ? "yes" : "no", wireless ? "yes" : "no",
		tunnel ? "yes" : "no", b24, b5, b6);
}


static void
test_icons_hvif()
{
	BFile file("/boot/system/apps/NetworkStatus", B_READ_ONLY);
	BResources resources(&file);
	int good = 0;
	BString bad;
	for (int32 i = 0; i < kNetworkIconCount; i++) {
		size_t size = 0;
		const void* data = resources.InitCheck() == B_OK
			? resources.LoadResource(B_VECTOR_ICON_TYPE, kNetworkIconFirst + i,
				&size) : NULL;
		BBitmap bitmap(BRect(0, 0, 31, 31), B_RGBA32);
		bool drawn = false;
		if (data != NULL && BIconUtils::GetVectorIcon((const uint8*)data,
				size, &bitmap) == B_OK) {
			// something visible was drawn
			const uint8* bits = (const uint8*)bitmap.Bits();
			int opaque = 0;
			for (int32 p = 0; p < (int32)bitmap.BitsLength(); p += 4)
				opaque += bits[p + 3] > 0x40 ? 1 : 0;
			drawn = opaque >= 8;
		}
		if (drawn)
			good++;
		else
			bad << " " << kNetworkIconFirst + i;
	}
	report("icons_hvif", good == kNetworkIconCount, "%d of %d icons draw%s%s",
		good, (int)kNetworkIconCount, bad.IsEmpty() ? "" : "; not:",
		bad.String());
}


static void
test_connectivity_reply()
{
	struct {
		const char*			reply;
		connectivity_result	want;
	} cases[] = {
		{ "HTTP/1.1 204 No Content\r\nContent-Length: 0\r\n\r\n",
			CONNECTIVITY_ONLINE },
		{ "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\n\r\nsuccess\n",
			CONNECTIVITY_ONLINE },
		{ "HTTP/1.0 302 Found\r\nLocation: http://portal/login\r\n\r\n",
			CONNECTIVITY_CAPTIVE },
		{ "HTTP/1.1 200 OK\r\n\r\n<html>Sign in to the hotel Wi-Fi</html>",
			CONNECTIVITY_CAPTIVE },
		{ "garbage", CONNECTIVITY_CAPTIVE },
		{ "", CONNECTIVITY_OFFLINE },
	};
	int count = sizeof(cases) / sizeof(cases[0]);
	int right = 0;
	for (int i = 0; i < count; i++) {
		if (connectivity_result_for_reply(cases[i].reply,
				strlen(cases[i].reply)) == cases[i].want)
			right++;
	}
	BString host, path;
	uint16 port = 0;
	bool url = parse_connectivity_url(kDefaultConnectivityURL, host, port,
			path)
		&& host == "detectportal.firefox.com" && port == 80
		&& path == "/success.txt";
	BString host2, path2;
	uint16 port2 = 0;
	url = url && parse_connectivity_url("http://127.0.0.1:8080", host2, port2,
			path2)
		&& host2 == "127.0.0.1" && port2 == 8080 && path2 == "/"
		&& !parse_connectivity_url("https://example.org/", host2, port2,
			path2);
	report("connectivity_reply", right == count && url, "%d of %d replies "
		"judged right; URLs %s", right, count, url ? "parsed" : "wrong");
}


struct local_server {
	int			fd;
	const char*	reply;
	int32		requests;
};


static status_t
serve(void* data)
{
	local_server* server = (local_server*)data;
	while (true) {
		int client = accept(server->fd, NULL, NULL);
		if (client < 0)
			break;
		char request[1024];
		ssize_t length = recv(client, request, sizeof(request) - 1, 0);
		if (length > 0) {
			atomic_add(&server->requests, 1);
			send(client, server->reply, strlen(server->reply), 0);
		}
		close(client);
	}
	return B_OK;
}


//!	A one-thread HTTP server on 127.0.0.1; returns its port, or 0.
static uint16
start_server(local_server& server, thread_id& thread)
{
	server.fd = socket(AF_INET, SOCK_STREAM, 0);
	server.requests = 0;
	sockaddr_in address;
	memset(&address, 0, sizeof(address));
	address.sin_len = sizeof(address);
	address.sin_family = AF_INET;
	address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	socklen_t length = sizeof(address);
	if (server.fd < 0
		|| bind(server.fd, (sockaddr*)&address, sizeof(address)) != 0
		|| listen(server.fd, 4) != 0
		|| getsockname(server.fd, (sockaddr*)&address, &length) != 0)
		return 0;
	thread = spawn_thread(serve, "http server", B_NORMAL_PRIORITY, &server);
	resume_thread(thread);
	return ntohs(address.sin_port);
}


static void
stop_server(local_server& server, thread_id thread)
{
	shutdown(server.fd, SHUT_RDWR);
	close(server.fd);
	status_t result;
	wait_for_thread(thread, &result);
}


static void
test_connectivity_local()
{
	static const char* kReplies[] = {
		"HTTP/1.1 204 No Content\r\nConnection: close\r\n\r\n",
		"HTTP/1.1 200 OK\r\nConnection: close\r\n\r\nsuccess\n",
		"HTTP/1.1 302 Found\r\nLocation: http://10.0.0.1/\r\n\r\n",
	};
	static const connectivity_result kWant[] = { CONNECTIVITY_ONLINE,
		CONNECTIVITY_ONLINE, CONNECTIVITY_CAPTIVE };
	int right = 0;
	BString detail;
	for (int i = 0; i < 3; i++) {
		local_server server;
		server.reply = kReplies[i];
		thread_id thread = -1;
		uint16 port = start_server(server, thread);
		BString url;
		url.SetToFormat("http://127.0.0.1:%u/check", port);
		bigtime_t start = system_time();
		connectivity_result result = port != 0
			? check_connectivity(url.String(), 3000000) : CONNECTIVITY_OFFLINE;
		detail << (i > 0 ? ", " : "") << (int)result << " in "
			<< (system_time() - start) / 1000 << " ms";
		if (result == kWant[i] && server.requests == 1)
			right++;
		if (port != 0)
			stop_server(server, thread);
	}

	// nothing listening: offline, quickly
	local_server closed;
	closed.reply = "";
	thread_id thread = -1;
	uint16 port = start_server(closed, thread);
	if (port != 0)
		stop_server(closed, thread);
	BString url;
	url.SetToFormat("http://127.0.0.1:%u/", port);
	bigtime_t start = system_time();
	bool offline = check_connectivity(url.String(), 3000000)
		== CONNECTIVITY_OFFLINE;
	bigtime_t offlineTime = system_time() - start;

	// settings: defaults, then written and read back
	char path[] = "/tmp/wifi_test_connectivityXXXXXX";
	int fd = mkstemp(path);
	if (fd >= 0)
		close(fd);
	unlink(path);
	connectivity_settings settings;
	load_connectivity_settings(settings, path);
	bool defaults = settings.enabled && settings.url == kDefaultConnectivityURL
		&& settings.interval == kDefaultConnectivityInterval;
	settings.enabled = false;
	settings.url = "http://127.0.0.1:1/x";
	settings.interval = 120;
	save_connectivity_settings(settings, path);
	connectivity_settings read;
	load_connectivity_settings(read, path);
	bool roundTrip = !read.enabled && read.url == "http://127.0.0.1:1/x"
		&& read.interval == 120;
	unlink(path);

	report("connectivity_local", right == 3 && offline && defaults
			&& roundTrip, "204, \"success\", redirect: %s (want 0, 0, 1); "
		"nothing listening: %s in %" B_PRIdBIGTIME " ms; settings: defaults "
		"%s, written and read %s", detail.String(),
		offline ? "offline" : "not offline", offlineTime / 1000,
		defaults ? "right" : "wrong", roundTrip ? "right" : "wrong");
}


//!	Runs "NetworkStatus --state" and returns its output.
static BString
network_status_state()
{
	BString output;
	FILE* pipe = popen("/boot/system/apps/NetworkStatus --state 2>&1", "r");
	if (pipe == NULL)
		return output;
	char line[512];
	while (fgets(line, sizeof(line), pipe) != NULL)
		output << line;
	pclose(pipe);
	return output;
}


static void
test_status_state()
{
	if (access("/boot/system/servers/app_server", F_OK) != 0
		|| access("/boot/system/apps/NetworkStatus", X_OK) != 0) {
		printf("CE-INFO wifi: no desktop or no NetworkStatus in this image\n");
		return;
	}

	BPath settingsPath;
	connectivity_settings_path(settingsPath);
	bool existed = access(settingsPath.Path(), F_OK) == 0;
	BString saved;
	if (existed) {
		FILE* file = fopen(settingsPath.Path(), "r");
		char line[512];
		while (file != NULL && fgets(line, sizeof(line), file) != NULL)
			saved << line;
		if (file != NULL)
			fclose(file);
	}

	unlink(settingsPath.Path());
	BString state = network_status_state();
	BString icon;
	icon.SetToFormat("icon %d %d\n", (int)kNetworkIconWiredDim,
		(int)kNetworkIconCross);
	bool noDevice = state.FindFirst(icon) >= 0
		&& state.FindFirst("state disconnected\n") >= 0
		&& state.FindFirst("tooltip No network device\n") >= 0;
	bool menu = state.FindFirst("menu Network preferences" B_UTF8_ELLIPSIS)
		>= 0;
	BString checkOn("check on ");
	checkOn << kDefaultConnectivityURL << "\n";
	bool defaultOn = state.FindFirst(checkOn) >= 0;

	// the Network preferences' switch
	connectivity_settings settings;
	settings.enabled = false;
	save_connectivity_settings(settings);
	BString offState = network_status_state();
	bool switchedOff = offState.FindFirst("check off ") >= 0;

	if (existed) {
		FILE* file = fopen(settingsPath.Path(), "w");
		if (file != NULL) {
			fputs(saved.String(), file);
			fclose(file);
		}
	} else
		unlink(settingsPath.Path());

	BString shown(state);
	shown.ReplaceAll("\n", " | ");
	report("status_state", noDevice && menu && defaultOn && switchedOff,
		"no card: %s; menu %s; check on by default %s, switched off %s: %s",
		noDevice ? "greyed plug, cross" : "wrong", menu ? "right" : "wrong",
		defaultOn ? "yes" : "no", switchedOff ? "yes" : "no",
		shown.String());
}


// #pragma mark - lkpictl wifi-stats counters


static uint32
frame(uint8* buffer, uint16 frameControl, bool group, uint32 length)
{
	memset(buffer, 0, length);
	buffer[0] = frameControl & 0xff;
	buffer[1] = frameControl >> 8;
	buffer[4] = group ? 0xff : 0x02;	// addr1
	return length;
}


static void
test_counters()
{
	uint8 beacon[200], data[1500], group[300], null[24], mgmt[60];
	frame(beacon, 0x0080, true, sizeof(beacon));	// beacon, broadcast
	frame(data, 0x0288, false, sizeof(data));	// QoS data, from DS
	frame(group, 0x0208, true, sizeof(group));	// data, multicast
	frame(null, 0x0148, false, sizeof(null));	// null function
	frame(mgmt, 0x00d0, false, sizeof(mgmt));	// action

	lkpi_wifi_counters rx;
	memset(&rx, 0, sizeof(rx));
	bool beaconRate = false, dataRate = true, groupRate = false;
	for (int i = 0; i < 10; i++) {
		lkpi_wc_rx(&rx, beacon, sizeof(beacon), true, -48);
		beaconRate = beaconRate
			|| lkpi_wc_rate_frame(beacon, sizeof(beacon));
	}
	for (int i = 0; i < 5; i++) {
		lkpi_wc_rx(&rx, data, sizeof(data), true, -50);
		dataRate = dataRate && lkpi_wc_rate_frame(data, sizeof(data));
	}
	lkpi_wc_rx(&rx, group, sizeof(group), true, -50);
	groupRate = lkpi_wc_rate_frame(group, sizeof(group));
	lkpi_wc_rx(&rx, null, sizeof(null), true, -50);
	bool shortFrame = lkpi_wc_rate_frame(data, 10);
	report("counters_rx", rx.rx_packets == 6
			&& rx.rx_bytes == 5 * sizeof(data) + sizeof(group)
			&& !beaconRate && dataRate && !groupRate && !shortFrame,
		"%llu packets, %llu bytes (want 6, %u); rate from beacons %s, "
		"unicast data %s, multicast %s, a 10-byte frame %s",
		(unsigned long long)rx.rx_packets, (unsigned long long)rx.rx_bytes,
		(unsigned)(5 * sizeof(data) + sizeof(group)),
		beaconRate ? "yes (wrong)" : "no", dataRate ? "yes" : "no (wrong)",
		groupRate ? "yes (wrong)" : "no", shortFrame ? "yes (wrong)" : "no");

	lkpi_wifi_counters tx;
	memset(&tx, 0, sizeof(tx));
	frame(data, 0x0188, false, sizeof(data));	// QoS data, to DS
	for (int i = 0; i < 4; i++)
		lkpi_wc_tx(&tx, data, sizeof(data));
	lkpi_wc_tx(&tx, mgmt, sizeof(mgmt));
	lkpi_wc_tx(&tx, null, sizeof(null));
	bool rate1 = lkpi_wc_tx_status(&tx, data, sizeof(data), true, 1);
	bool rate2 = lkpi_wc_tx_status(&tx, data, sizeof(data), true, 3);
	bool rate3 = lkpi_wc_tx_status(&tx, data, sizeof(data), true, 0);
	bool rate4 = lkpi_wc_tx_status(&tx, data, sizeof(data), false, 8);
	bool rateMgmt = lkpi_wc_tx_status(&tx, mgmt, sizeof(mgmt), true, 1);
	report("counters_tx", tx.tx_packets == 4 && tx.tx_bytes == 4 * sizeof(data)
			&& tx.tx_acked == 3 && tx.tx_failed == 1 && tx.tx_retries == 9
			&& rate1 && rate2 && rate3 && !rate4 && !rateMgmt,
		"%llu sent (%llu bytes), %llu acknowledged, %llu failed, %llu "
		"retries (want 4, %u, 3, 1, 9); rate from acked data %s, failed "
		"data %s, management %s", (unsigned long long)tx.tx_packets,
		(unsigned long long)tx.tx_bytes, (unsigned long long)tx.tx_acked,
		(unsigned long long)tx.tx_failed, (unsigned long long)tx.tx_retries,
		(unsigned)(4 * sizeof(data)),
		rate1 && rate2 && rate3 ? "yes" : "no (wrong)",
		rate4 ? "yes (wrong)" : "no", rateMgmt ? "yes (wrong)" : "no");

	lkpi_wifi_counters sig;
	memset(&sig, 0, sizeof(sig));
	int none = lkpi_wc_signal(&sig);
	lkpi_wc_rx(&sig, beacon, sizeof(beacon), false, -40);
	lkpi_wc_rx(&sig, beacon, sizeof(beacon), true, 0);
	lkpi_wc_rx(&sig, beacon, sizeof(beacon), true, 12);
	int invalid = lkpi_wc_signal(&sig);
	lkpi_wc_rx(&sig, beacon, sizeof(beacon), true, -60);
	int first = lkpi_wc_signal(&sig);
	for (int i = 0; i < 40; i++)
		lkpi_wc_rx(&sig, beacon, sizeof(beacon), true, -44);
	int settled = lkpi_wc_signal(&sig);
	lkpi_wc_rx(&sig, beacon, sizeof(beacon), true, -80);
	int afterDip = lkpi_wc_signal(&sig);
	report("counters_signal", none == 0 && invalid == 0 && first == -60
			&& settled >= -46 && settled <= -44 && afterDip < settled
			&& afterDip > -52 && sig.last_signal == -80,
		"none %d, after invalid values %d (want 0, 0), first %d (want -60), "
		"after 40 frames at -44: %d, one at -80: %d average, last %d",
		none, invalid, first, settled, afterDip, (int)sig.last_signal);

	// A synthetic skb: the receive status in its control buffer, as
	// mac80211 keeps it (struct ieee80211_rx_status, flag word).
	struct {
		uint8 data[64];
		struct { uint32 flag; } cb;
	} skb;
	memset(&skb, 0, sizeof(skb));
	frame(skb.data, 0x4288, false, sizeof(skb.data));	// protected data
	skb.cb.flag = (1U << 3) | (1U << 4);	// decrypted, IV stripped
	bool normal = lkpi_wc_rx_for_station(skb.cb.flag);
	skb.cb.flag |= LKPI_WC_RX_FLAG_ONLY_MONITOR;	// the card's replay check
	bool replay = lkpi_wc_rx_for_station(skb.cb.flag);
	report("counters_only_monitor", normal && !replay
			&& LKPI_WC_RX_FLAG_ONLY_MONITOR == (1U << 25),
		"decrypted frame to the station %s, the same marked for monitors "
		"only %s (want yes, no); flag bit %#x (mac80211: BIT(25))",
		normal ? "yes" : "no", replay ? "yes (wrong)" : "no",
		(unsigned)LKPI_WC_RX_FLAG_ONLY_MONITOR);
}


// #pragma mark - software fallback of a key


// net80211's key flags (ieee80211_crypto.h)
static const uint32 kKeySWEncrypt = 0x10, kKeySWDecrypt = 0x20,
	kKeySWEnMic = 0x40, kKeySWDeMic = 0x80;

// A CCMP key as net80211 keeps it, with ccmp_setkey()'s rule: the AES key
// schedule is built only when the key is encrypted in software.
struct fallback_key {
	uint32	flags;
	uint8	key[16];
	uint32	keylen;
	uint8	schedule[16];
	bool	schedule_built;
	int		setkey_calls;
};


static int
fallback_ccmp_setkey(void* cookie)
{
	fallback_key* key = (fallback_key*)cookie;
	key->setkey_calls++;
	if (key->keylen != 16)
		return 0;
	if ((key->flags & kKeySWEncrypt) != 0) {
		// stands for rijndael_set_key(); any schedule derived from the key
		for (int i = 0; i < 16; i++)
			key->schedule[i] = key->key[i] ^ (uint8)(0x5a + i);
		key->schedule_built = true;
	}
	return 1;
}


static void
test_key_fallback()
{
	// hw_crypto on: newkey left the software flags clear, setkey ran once
	// and built no schedule, then the card's set_key failed
	fallback_key key;
	memset(&key, 0, sizeof(key));
	for (int i = 0; i < 16; i++)
		key.key[i] = i + 1;
	key.keylen = 16;
	fallback_ccmp_setkey(&key);
	bool emptyBefore = !key.schedule_built;

	int usable = lkpi_key_to_software(&key.flags, kKeySWEncrypt | kKeySWDecrypt,
		kKeySWEnMic | kKeySWDeMic, false, fallback_ccmp_setkey, &key);
	bool flags = (key.flags & (kKeySWEncrypt | kKeySWDecrypt))
			== (kKeySWEncrypt | kKeySWDecrypt)
		&& (key.flags & (kKeySWEnMic | kKeySWDeMic)) == 0;
	bool schedule = key.schedule_built && key.schedule[0] == (1 ^ 0x5a)
		&& key.schedule[15] == (16 ^ 0x69);

	fallback_key bad;
	memset(&bad, 0, sizeof(bad));
	bad.keylen = 5;
	int refused = lkpi_key_to_software(&bad.flags,
		kKeySWEncrypt | kKeySWDecrypt, kKeySWEnMic | kKeySWDeMic, true,
		fallback_ccmp_setkey, &bad);
	report("key_fallback", emptyBefore && usable == 1 && flags && schedule
			&& key.setkey_calls == 2 && refused == 0
			&& (bad.flags & kKeySWEnMic) != 0,
		"schedule before the fallback %s; after: usable %d, software flags "
		"%s, schedule %s, setkey called %d times (want 2); a key the cipher "
		"refuses: %d (want 0)", emptyBefore ? "empty" : "built",
		usable, flags ? "set" : "wrong", schedule ? "built" : "EMPTY",
		key.setkey_calls, refused);
}


int
main()
{
	BApplication app("application/x-vnd.Renga-wifi-test");
	printf("CE-SUITE " SUITE " START\n");
	fflush(stdout);
	test_groups();
	test_setting();
	test_band();
	test_band_filter();
	test_band_history();
	test_band_setting();
	test_supplicant();
	test_icon_logic();
	test_icon_kind();
	test_icons_hvif();
	test_connectivity_reply();
	test_connectivity_local();
	test_status_state();
	test_counters();
	test_key_fallback();
	printf("CE-SUITE " SUITE " DONE failures=%d\n", sFailures);
	return sFailures == 0 ? 0 : 1;
}
