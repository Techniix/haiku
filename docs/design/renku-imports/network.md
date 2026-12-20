# Ledger: network (RenkuOS scan, relay M-9, 2026-12-13)

Area: network stack, Wi-Fi, Bluetooth, compat layers, net_server. Input: slice-network.json (115 units),
RenkuOS scanned up to `25d5ad3271`. Compared against `origin/ce/main` (Renga, c5368a04de) and
`haiku-upstream/master`. No code was changed. Nothing was built or run; the evidence comes from `git grep`,
`git diff` and `git apply --check` against Renga's tree.

The table has 119 rows for 115 units. Some multi-commit units are split by commit (#1185, #1217, #950, #471, #199,
#474), and a few trivial or same-series units are grouped (#607+#722, RTL8723BS #500-#505+#782).

**Decision counts:**

| Decision | Rows | Notes |
| --- | --- | --- |
| take | 47 | Includes 3 "take later" rows for RTL8723BS/SDIO, which wait on the mmc/sdhci SDIO work, and #1000 "take staged" |
| port | 38 | |
| upstream | 16 | |
| option | 8 | The mwx series |
| have | 4 | |
| skip | 6 | |

**Upstream overlap.** In December 2026 upstream Haiku landed many network and libnetapi hardening commits, several
marked "discovered via RenkuOS". The code differs from Renku's, so the scan's `upstream=0` is misleading. Renga has
none of the 36 upstream network commits since its base. For a unit that upstream partly covers, the decision is
`upstream` plus a `port` of Renku's remainder. Take the upstream commit first; doing it the other way round
conflicts.

## 1. Ledger table

| Renku PR/commit | Area | What it does (one line) | Renga/upstream equivalent | Decision | Batch-19 group | Protected | Tests | Licence |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| #153 (6ce9caa09a / 01dd34b745) | net stack | socket_aborted() re-checks the child's parent under parent->lock (double list removal, double release) | Bug present in both: origin/ce/main net_socket.cpp:socket_aborted (l.849-870) has no re-check; upstream the same | take | a | no | none (race; tcp_shell has its own socket module) | MIT |
| #143 (557dfa04be / 203ddc8de9) | net stack, unix, bluetooth | get_domain_protocols() locks sChainLock on its error path; fShutdownRead init; inverted NULL check in bluetooth_print_address() | have: Renga stack.cpp:get_domain_protocols already holds sChainLock on that path; fShutdownRead(false) is in the base (upstream 7e9f0308c2); bluetooth_address.cpp already equals Renku's post-image. Only the `next(NULL)` initialisers in family::family/chain::chain are missing (cosmetic) | have (optional 2-line port of the next(NULL) initialisers) | a | no | none | MIT (graviton, MIT) |
| #1251 (89c02f568d / bb639936c5) | datalink | Roll back the deframer, IPv6 handler and device interface on init/bind failure | Bug present in both: ethernet_frame.cpp:ethernet_frame_init, ipv6_datagram.cpp:ipv6_datalink_init (l.1000), link.cpp:LinkProtocol::Bind (l.175, leaks the acquire_device_interface ref) | take (applies cleanly) | a | no | none | MIT |
| #1250 (dbc37bfa94 / fad1be1356) | tunnel device | Error paths in tunnel_init/open/read: remove from gDevices before delete, destroy select_lock, reset open_count, free the dequeued buffer | Renga tunnel.cpp is identical to Renku's pre-image (same as upstream): bug present | take (applies cleanly) | a | no | none | MIT |
| #1249 (aa77dace05 / b2906b952e) | loopback_frame, ppp_frame | Unregister the real frame types (not 0) in uninit; ppp_frame init unwinds in reverse | Bug present in both: loopback_frame.cpp:loopback_frame_uninit l.98 and ppp_frame.cpp:ppp_frame_uninit unregister type 0 | take (applies cleanly; order it after the loopback err3 hunk of 14cf2510d5 or alone) | a | no | none | MIT |
| #931 (65df5181e9 / 49f64a8d3f) | TCP, net_socket | TCP data offset bound, option length byte, SACK length >= 2, window shift capped at 14; cmsghdr tail check in sendmsg | Partly upstream: 649025b545 (headerLength > size), 1a24ddffa6 (SACK length > 2), 14dee8615e (dataLen < sizeof(cmsghdr)). Not covered anywhere: the window-shift cap and the "option needs a length byte" check. Renga tcp.cpp:process_options l.218 stores the peer's shift as is, and TCPEndpoint.cpp l.1614 uses it as fSendWindowShift, so a remote shift above 31 is an undefined shift | upstream (3 commits) + port (window-shift clamp, size<2 check) | a | no | none | MIT |
| #912 (fbf83fb9e3 / d7e36a45e8) | IPv4/IPv6 fragments, TCP, socket syscalls | Fragment stale-timer race (DeleteRemoved), 512-packet cap, TCP maxSegmentShifted divide by zero, recvmsg/getsockopt copy no more than the user buffer | Fragment race and cap: upstream 80efdad9de + 1274f9f191 (cap 64). Upstream's StaleTimer still hashes the possibly freed packet in sFragmentHash.Remove(packet); Renku's DeleteRemoved (cancel, then is_timer_running) is the safer variant. Divide by zero: present in Renga TCPEndpoint.cpp:_UpdateReceiveBuffer l.1515 and upstream. Unclamped SO_RCVBUF can drive fReceiveWindowShift to 14, and 1460>>14 == 0. getsockopt: Renga socket.cpp:_user_getsockopt l.1354 copies `length` bytes and never writes the length back (upstream c82b8b8b94 adds the write-back but not the min) | done: Renku d7e36a45e8 is already in Renga as aed1cbc7d0 (fragment race and 512 cap, divide by zero, recvmsg/getsockopt lengths); the window-shift cap and option size checks are in tcp.cpp process_options. Upstream 80efdad9de/1274f9f191 duplicate it and are not taken (checked batch 21, M-22 a) | a | yes (src/system/kernel/fs/socket.cpp) | none | MIT |
| 14cf2510d5 (#971) | net_socket, IPv4 frag/multicast, ARP, ICMP, unix, ring_buffer | Clamp SO_SNDBUF/SO_RCVBUF to 1 KiB-2 MiB; fragment memory cap; multicast reference fixes and limits; ARP cache cap and learning only for us; error-path releases | Mixed. **have**: UnblockSource/DropSSM already Remove() in Renga; ICMP error_reply already frees on domain==NULL. **upstream**: packetLength < headerLength (649025b545), send_data route leak (28aef0e5a3), ring buffer size (c5452266b7). **missing in Renga and upstream**: socket buffer clamp (net_socket.cpp:socket_set_option l.1605/1612 stores the raw value); UnixFifo size (UnixStreamEndpoint.cpp l.305-306 builds UnixFifo from the raw buffer_size, and only SetBufferCapacity clamps); get_multicast_interface ref leak (ipv4.cpp l.1046 "TODO: leaks references"); ARP cache unbounded; fragment memory cap; loopback_frame_init err3 | upstream (3 commits) + port (buffer clamp, UnixBufferQueue clamp, multicast refs/limits, ARP limit, fragment memory, loopback err3) | a | yes (ring_buffer.cpp, src/system/kernel/util; take it from upstream); AF_UNIX hunk touches a Renga component | none | MIT |
| e7c1c7e662 | net stack ioctls | User-address checks for ifc_buf and route addresses, root for configuration ioctls (blanket IOC_IN rule), ARP syscall root/user range, UDP <1024 root; adds net_ioctl_permissions_test | Mostly upstream: 32ba344852 (geteuid in datalink/interfaces/routes), 61308a9ca6 (IS_USER_ADDRESS on ifc_buf), 735cb6e8a8 (ARP), f20304dfa7 (UDP reserved ports). Not covered upstream: user_copy_address() range checks and sa_len<2 in routes.cpp, and root for SIOCSIFMTU/SIOCSIFMEDIA/SIOCSPACKETCAP/SIOCSDRVSPEC. Renku's blanket "IOC_IN-only means root" rule risks breaking Renguin and Linux ioctls run as non-root | upstream + port (routes.cpp user_copy_address checks, the missing SIOCS* root checks as an explicit list, not the IOC_IN blanket rule; the test) | a | no | src/tests/add-ons/kernel/network/net_ioctl_permissions_test.c (SimpleTest; runs in the QEMU harness as root, drops to euid 65534) | MIT (airos-works, MIT) |
| #937 (8d791fb501 / 97aff4f87b) | libnetwork resolver | getanswer() checks RR fixed part, rdlength and SRV length against eom | Renga and upstream getaddrinfo.c are identical to the pre-image: bug present | take (applies cleanly) | a | no | none | BSD (NetBSD/KAME) |
| #950 (3a9e209c1a / a0e949babc) | net_server DHCP, libnetservices | DHCP option fits its field, OVERLOAD size, 4-byte address/time options; HTTP chunk size bound | DHCPClient.cpp in Renga = upstream = pre-image: bug present (dhcp_message::NextOption, DHCPClient::_ParseOptions). HTTP half: Renga HttpRequest.cpp = pre-image, so the strtol chunk-size overflow is present (that half is judged with the kits units) | port (fold into one DHCP hardening commit with #881) | a | no | none | MIT |
| #881 (fafa67cdf8) | net_server DHCP | NextOption bounded by the received length, Type() validates, PutOption bounds, size checks per option, unicast/netmask validation, getentropy xid | Renga DHCPClient.cpp = upstream (no hardening) | port (squash with #950's DHCP half; drop the blank-line and indent damage in 64f09d54be) | a | no | none | MIT (r5os port, MIT) |
| #1130 (f376e8304c / 267a4328f7) | net_server | DHCP negotiator sends its configuration without waiting for a reply; NetServer drops stale auto-config messages | Deadlock present: Renga DHCPClient.cpp:_Negotiate l.660/667 uses SendMessage(&msg, &reply) | port (adapt: kResolverSource* fields come from #947; keep only the no-wait plus _IsFromLooperForDevice) | a | no | none | MIT |
| #989 (9f6ab22f64 / f549b099b7) | launch_daemon | network_available only when an interface has a non-wildcard address | Renga and upstream NetworkWatcher.cpp = pre-image | take (applies cleanly) | a | no | none | MIT |
| #794 (554ffdee77) | net_server, Network prefs | Restore the static default route when an interface comes up again; show the saved gateway | Not in Renga or upstream (tickets #9695/#16349 open) | take (both apply; NetServer hunk applies to Renga) | a | no | none | MIT |
| #472 (9c224b34c9) | net_server | Auto-join retries after 30 s; remember interactively joined networks | Renga AutoconfigLooper.cpp l.197-203 still has the "never reset fJoiningNetwork" TODO; no _RememberNetwork | port (as one series with #685, #781) | d | no | none | MIT |
| #685 (0f21d40611) | net_server | Do not auto-join a protected network from a name-only entry; check authentication_mode as BNetworkSettings stores it | Not in Renga; depends on #472 | port (with #472, #781) | d | no | none | MIT |
| #781 (8b5b3aaa66) | net_server | Pause auto-join during a user join, exponential back-off, remember a network only after DHCP succeeds | Not in Renga; depends on #472. Must be merged around Renga's _ApplyBandPreference/_JoinNetwork changes (32c6ef1b6f); textual conflict in NetServer.cpp | port (with #472, #685) | d | no | none | MIT |
| #976 (63f435e805 / 28210e3691) | net_server, WPASupplicant.h | Stop auto-joins after the user cancels the password dialog (kMsgWPAJoinNetworkReply) | Needs a matching wpa_supplicant (HaikuPorts) that sends 'WPAr' and honours "automatic"; Renga has neither | skip: depends on an out-of-tree wpa_supplicant change; revisit with it | d | no | none | MIT |
| #947 (3f422612e8) | net_server, kernel IPv6 | IPv6 SLAAC, DHCPv6, DAD clients (~3 k lines), per-interface resolver state; kernel: bring up late domain datalinks, keep the stored header in clones, hop-limit fix | No IPv6 autoconfiguration in Renga or upstream (AutoconfigLooper `//_ConfigureIPv6(); // TODO`). The hop-limit hunk conflicts: Renga fixed it its own way in 836867b51a (buffer->hop_limit, ipv6.cpp l.1824-1835), so keep Renga's | port (new capability, later batch; take the net_server clients + interfaces.cpp datalink-up + net_buffer clone fix; drop the ipv6.cpp hop-limit hunk) | d | no | none (none added) | MIT (r5os, SPDX MIT) |
| #888 (275750b656) | network/policy module | Kernel connection-policy module ("ask before an app connects"), decider via generic syscall | Nothing in Renga or upstream. No decider program in Renku's tree either | skip: no in-tree decider; revisit as an option when a firewall app exists | d | build/jam/packages | none | MIT |
| #889 (6449e992cd) | TCP, UDP, net_socket | TCP/UDP ask the policy module before connections; net_socket gains get_owner() | Depends on #888. Does not apply to Renga: conflicts in TCPEndpoint.cpp/.h with Renga's keepalive (9c6d91571f), abortive close (efd6464abe) and TCP_INFO (dcb5350b59). Changes the net_socket_module_info ABI | skip: same as #888; if taken later, port by hand into Renga's TCPEndpoint | d | no | none | MIT |
| #1270 (d982e37f42) | libnetapi, freebsd_wlan | Validates the lengths and offsets of scan and station records in BNetworkDevice (`is_valid_scan_result`/`is_valid_station_info`, IE length checks). Clamps `getstainfo_common` space to `i_len - off`. | Renga: NetworkDevice.cpp has no record validation. ieee80211_ioctl.c:494 still clamps to `i_len`, so the kernel copies `off` bytes past the caller's buffer. Upstream: same bug in both. | port (apply after #1213 and upstream 4e373073ca; the ioctl.c one-liner applies as is) | a | no (src/libs/compat/freebsd_wlan; does not touch the LinuxKPI path) | none | MIT/BSD-2 (net80211) |
| #1254 (7e343a42ba) | libnetservices | For HTTPS through a proxy, resolves the origin, not the proxy, as the CONNECT peer. | Renga HttpRequest.cpp `BHttpRequest::_ProtocolLoop` (~l.419) still resolves the proxy, so HTTPS tunnels to the proxy itself. Upstream has the same bug. | take (together with #880 and 877cba1cd3) | a | no | none | MIT |
| #1216 (e5b05abb86) | libnetapi | Gives `BNetworkDevice::Scan(true)` a 30 s timeout, and deletes the listener on the "interface up failed" path. | Renga NetworkDevice.cpp `BNetworkDevice::Scan` calls `wait_for_thread` with no timeout and leaks the listener. Upstream has the same. | take | a | no | none | MIT |
| #1215 (a2406734f6) | libnetapi | BAbstractSocket copy constructor: copies fIsBound, and does not dup() an unopened fd. | Renga has the bug (`BAbstractSocket::BAbstractSocket(const BAbstractSocket&)`). Upstream 6e8d1d0fc8 removes the copy constructors instead (public ABI change in headers/os/net). | port (keeps ABI; the architect may prefer upstream 6e8d1d0fc8, see Notes) | a | no for Renku's fix; upstream's alternative touches headers/os/net | none | MIT |
| #1214 (c13168ff4a) | libnetapi | Advances the cookie in `GetNextPersistentNetwork()`. | upstream 13f94dc856 (same fix; Renku also rejects a NULL cookie) | upstream | a | no | none | MIT |
| #1213 (be43269137) | libnetapi | Sets (not ORs) wireless_network flags, needs an SSID before matching a station by name, and copies SSIDs without a strlcpy over-read. | upstream 4e373073ca fixes the first two. The strlcpy over-read in `parse_ie`, `get_ssid_from_ie` and `get_scan_result(s)` remains in Renga and upstream. | upstream + port (only `copy_ssid` for the over-read) | a | no | none | MIT |
| #1212 (791f55127b) | libnetapi | The BSecureSocket copy no longer shares the SSL/BIO (double free); the copy starts disconnected. | Renga SecureSocket.cpp `BSecureSocket(const BSecureSocket&)` shallow-copies Private (TODO in the code). Upstream 6e8d1d0fc8 removes the copy constructor. | port (same choice as #1215) | a | no | none | MIT |
| #1210 (e8debcfb4e) | libnetapi R5 classes | Fixes BNetBuffer Append/RemoveMessage, Archive (Size, BArchivable), BNetAddress archive init and BNetEndpoint::Bind status. Adds NetR5ClassesTest. | upstream fd7e76eae0, 3b68db5f6a and 219c329333 fix the archive class name, Bind status and init. Upstream still lacks the RemoveMessage fix (it expects a B_MESSAGE_TYPE header that is never written) and archives `BytesRemaining()`. Upstream 219c329333 introduces an inverted `if (flattenedData.IsValid()) return B_NO_MEMORY;`, so AppendMessage always fails. Renga NetBuffer.cpp:222 appends `&flattenedData` (the pointer's address). | port (RemoveMessage, Archive Size(), AppendMessage; fix upstream's inverted check if upstream is synced) + take the test | a | no | NetR5ClassesTest (offline) | MIT |
| #1209 (5713a2ba61) | libnetapi | NetworkServiceSettings reads "disabled", terminates kInterfaceNetworkTemplate, and formats the MAC as `%02x`. | Renga and upstream NetworkSettings.cpp have all three bugs (`BNetworkServiceSettings(const BMessage&)`, the template, `_ConvertNetworkToSettings`). | take | a | no | NetworkServiceSettingsTest (offline) | MIT |
| #1208 (a6944baa41) | libnetapi | The resolver strips `[v6]` brackets, and an empty port falls back to the service. | Renga and upstream `BNetworkAddressResolver::SetTo(int, const char*, const char*, uint32)` keep the brackets, so `[::1]:8080` fails. | take (Jamfile hunk needs a manual merge) | a | no | NetworkAddressBracketTest (offline) | MIT |
| #1207 (62b67ae067) | libnetapi | Fixes the IPv6 PrefixLength bit order and AF_LINK operator<. | upstream a207963f5c and 6e232d4fd4 (equivalent) | upstream (+ take NetworkAddressPrefixTest) | a | no | NetworkAddressPrefixTest (offline) | MIT |
| #1206 (87d822b352) | libnetapi | Bounds the lengths in BNetworkAddress: ss_len in Unflatten, AF_LINK nlen/alen/slen, Length() clamp, operator=, and the `_ParseLinkAddress` 117..128 octet overflow. | upstream 4e20a3523f and 26dd6a7ee1 cover SetTo, Unflatten ss_len>128 and Unset(). In upstream and Renga, `_ParseLinkAddress` still has `uint8 linkAddress[128]` and SetToLinkLevel allows up to 128 where only 116 fit, which overwrites fStatus/fHostName. The AF_LINK inner-length check and the Length() clamp are also missing. | upstream + port (the remainder) + take the test | a | no | NetworkAddressBoundsTest (offline, fuzz-derived) | MIT |
| #1219 (4 commits, 647b2b7433) | libnetapi | BSocketMessenger: whole-message I/O, serialised sends, reader stopped before close, 64 MiB size bound. | upstream 7fcc315fe1 and a2cc3fccc8 rework it as BStreamMessenger (headers/private/shared). Renga has the old file and no in-tree users. Upstream reads a peer-supplied uint32 size with no bound. | upstream (when syncing; low value). Do not take Renku's. | a | no | none | MIT |
| #1217 ac471478bf | libnetapi | ResolveForDestination: NULL check on route->source, and copies only sa_len. | Renga and upstream `BNetworkAddress::ResolveForDestination` memcpy from `route->source` unchecked | take | a | no | none | MIT |
| #1217 877cba1cd3 | libnetapi | Proxy CONNECT uses the numeric address when there is no host name, and brackets IPv6. | Renga and upstream `BProxySecureSocket::Connect` send `CONNECT :443` for address-only peers | port (stacked on #880) | a | no | none | MIT |
| #1185 df60a01501 | libnetapi | Resolver cache entries expire after 60 s. | upstream e6705d2831 (patch-identical), and upstream 08065e7274 (MoveItem fencepost, which Renku still has) | upstream (e6705d2831 + 08065e7274) | a | yes (headers/os/net/NetworkAddressResolver.h, private members only) | none | MIT |
| #1185 919ecd85a4 | tests | Cache expiry regression test | none upstream | take | a | no | NetworkAddressResolverCacheTest (offline) | MIT |
| #1174 (3 commits, 97c0229999) | libnetservices, libpackage | A timeout set before Run() is applied (fTimeout); B_WOULD_BLOCK becomes B_TIMED_OUT; FetchFileJob gets a 60 s inactivity timeout and resumes up to 5 times. Adds a test. | Renga and upstream `BNetworkRequest::SetTimeout` drop the value when there is no socket, and FetchFileJob.cpp `Execute` sets no timeout (pkgman can hang forever). Renga's FetchFileJob.cpp is unchanged from origin/master. | take | a | no (src/kits/package/FetchFileJob.cpp is not package-guard code, but see Notes) | http_request_timeout_test (loopback) | MIT |
| #1197 (8da8076a59) | libnetapi | BNetAddress::SetTo(host, proto, service) applies ntohs to s_port. | Renga and upstream NetAddress.cpp `BNetAddress::SetTo(const char*, const char*, const char*)` pass network order (ftp becomes 5376) | take | a | no | NetAddressTest addition (offline) | MIT |
| #1024 (d0cb8f6821) | libnetapi | Reconnecting a BSecureSocket makes a new BIO (use-after-free). | upstream 7b4598838a (same bug, fixed by rebuilding Private) | upstream | a | no | none | MIT |
| #878 (2 commits, b18530fd96) | libnetservices | Cookies: path boundary (/foo vs /foobar), `_CanBeSetFromDomain` rewritten (negative pointer arithmetic), Max-Age clamp, control characters rejected in name/value/path, CookieJar Unflatten end-of-buffer loop. | Renga and upstream NetworkCookie.cpp `_CanBeSetFromDomain` index `cookieDomain.String() + difference` with difference<0 (out-of-bounds read). `IsValidForPath` is a prefix-only check. NetworkCookieJar.cpp `Unflatten` loops forever on a last line without '\n'. | take | a | no | CookieTest additions (cppunit, offline) | MIT |
| #879 (3 commits, 01395bbbdd) | libnetservices2 | Strict HTTP parsing: version, status digits, Content-Length (no negatives), chunk size, Transfer-Encoding. Decompression streamed with a 64 MiB cap. TE+CL follows chunked (RFC 9112). | Renga and upstream HttpParser.cpp: `std::stol` Content-Length and `std::stoll` chunk accept negatives, and the decompressed body is buffered with no cap. | take (medium risk: stricter parsing may reject sloppy servers) | a | no | HttpProtocolTest additions (need testserver.py / Python) | MIT |
| #880 (2 commits, f523516911) | libnetapi | TLS: TLS 1.2 minimum, checked OpenSSL return values, the ASN1_TIME_to_tm/timegm certificate dates, a bounded proxy CONNECT response parser, and SNI/hostname verification of the target through a proxy. | Renga ProxySecureSocket.cpp `Connect` does `sscanf(... %*[^\r\n] ...)` with `matches != 2`, so proxied HTTPS always fails. It calls `_SetupConnect()` with no host, so there is no hostname verification through a proxy. Certificate.cpp `parse_ASN1` assumes a 2-digit year and local time. Upstream has the same, except for context recreation. | port (keep `TLS_client_method()`; drop ea0d5acf6e's switch to `TLS_method()`; merge around upstream 19d0ba99d5 and 7b4598838a in `_SetupCommon`) | a | no | none | MIT |
| #950 a0e949babc (HTTP half) | libnetservices | Validates the chunk size from strtol (negative or huge gives B_BAD_DATA). | Renga and upstream HttpRequest.cpp `_MakeRequest` use `strtol` unchecked, so `chunkSize + 2` overflows | take (DHCP half: see the #950 row above) | a | no | none | MIT |
| #252 d8089a1293 (13 commits) | BT kernel: l2cap, btCoreData, hci, h2generic, SDPBuffer, hid_shared | Bounds the SDP lengths a remote device sends (stack VLA from a 32-bit length off the air). Fixes ReadString writing over the caller's stack, ident reuse, L2CAP pending, config and close (a NULL deref and endless waits), a socket ref released twice, and lost-link readers that never wake. Drops a gone controller's connections and fixes the list corruption on handle reuse. h2generic: fragmented ACL (was panic()), stall recovery with resend threads waited at close, SCO left at zero bandwidth. hid_shared: joystick thread use-after-free and zeroed data. Adds the bluetooth_hid.h interface | None. Renga = upstream: SDPBuffer.h `char value[length]`, `ReadExactly(&str, ...)`, ConnectionInterface.cpp `free_command_ident` void, `AddConnection` `goto update` re-add, L2capEndpointManager::Disconnected only flags. Upstream b7a879960e touches the same l2cap files (context only) | port: cherry-pick 11 commits. h2generic commits sit on Renku PR #178 (Intel loader, drivers-a slice): take #178 first or resolve context. Hand-port 823649eb6e onto Renga's JoystickProtocolHandler (GamepadEvdevBridge members). c7ae9ae1a0 (header) goes with #396 | a | yes (drivers/bluetooth, drivers/input/hid_shared, headers/os/bluetooth) | none. BT is not reachable in QEMU (no BT controller emulation); hardware only. SDPBuffer bound could get a CE-TEST unit test | MIT (Haiku files) |
| #999 dca6339011 (2) | BT kernel: btCoreData, hci, HCI headers | PostACL sends one packet's fragments under one lock (Renga: `// TODO: ATOMIC!`) and drops the whole packet if a header prepend fails. Drops links after a controller reset. Tracks link security (encrypted, authenticated, auth deadline via atomic_set64). Adds `aclRoom` to bluetooth_device and the HCI defs for passkey and read key size | None. Renga hci/bluetooth.cpp:PostACL has the TODO; BTCoreData.cpp:PostEvent has no CMD_COMPLETE(reset) handling | port: take the ACL atomicity, whole-packet drop and reset handling. The security fields and aclRoom have no consumer anywhere in renku/main (L2CAP security mode 4 is not written yet). Take them with the rest only to keep the cherry-pick whole. Needs #252 (RemoveConnections, bool free_command_ident) | a | yes (headers/os/bluetooth/HCI/*, kernel bluetooth module). bluetooth_device layout changes, so rebuild module and drivers together | none | MIT (Haiku files; one commit Assisted-by Claude) |
| #315 f8ecd0ef55 (2) | BT server + kit | Server: a conn-state request for an unknown device dereferenced NULL. Kit: GetConnectionState() named no controller and read an uninitialized state (prefs showed every paired device connected) | None. Renga BluetoothServer.cpp:MessageReceived BT_REQ_CONN_STATE does `rd->conn_state` with no NULL check. RemoteDevice.cpp:GetConnectionState has no hci_id | take | a | no | none | MIT |
| #481 cd7d29a888 (5) | libbluetooth (kit) | Zeroes HCI command buffers (calloc). Enables Secure Simple Pairing and its event mask on BT 2.1+. Fixes clock-offset valid bit and endianness. Fixes GetProperty() writing a uint32 into a uint16/uint8 on the stack in Connect(). Gives page-scan defaults to paired devices. 20 s remote-name timeout. Adds the BT_MSG_GET_CONNECTED_DEVICES request. Owner-less remote devices fall back to the local device | None. Renga CommandManager.cpp:buildCommand uses malloc. RemoteDevice.cpp:Connect has `(uint32*)&packetType` and `(uint32*)&roleSwitch` (stack overwrite). LocalDevice has no _EnableSimplePairing | take | a (SSP part d) | yes (headers/os/bluetooth/LocalDevice.h: one private method, no ABI break for users) | none | MIT |
| #582 9e5d4e78b8 (5) | bluetooth_server | Pairing and connection fixes: role switch, keys saved when they arrive through a temp file (they were read back as a pointer into linkkey_t and saved only at quit), NULL-device crashes. One link-state machine with handles valid only while up. Lists locked between looper and event thread, SDP read in its own thread. Inquiry result size bound (count from the air). SCO no longer drops the ACL state. Re-opens a controller that re-enumerates. BNotification instead of the incoming-connection window, Deskbar connected list, it.catkeys | None. Renga LocalDeviceImpl.cpp:InquiryResult/InquiryResultWithRSSI read `count` responses with no length check. LocalDeviceImpl.cpp:151 `FindData("link key", ..., (const void**)&rd->link_key)` stores a pointer in the key | port: cherry-pick. Context drifts in SDPClient.cpp and bluetooth_server.rdef because Renku lacks origin/master 9caa3a414a and upstream's icon change, so resolve toward Renga's/upstream's version. Needs #481 (BT_MSG_GET_CONNECTED_DEVICES) | a (notifications/Deskbar part d) | no | none | MIT (new Notifications.cpp by A. Bernardi, MIT) |
| #901 3819c50601 | BT public header | RemoteDevice.h (public) stops including private bluetoothserver_p.h; moved to RemoteDevice.cpp | Renga and upstream both still include it at headers/os/bluetooth/RemoteDevice.h:12 | take (build check: any Renga file that got BT_* message codes through RemoteDevice.h must include bluetoothserver_p.h itself) | a | yes (headers/os) | none | MIT |
| #1057 d0a2f731ca | Bluetooth preferences | Finds the local-device menu item by its LocalDevice pointer, not by label (NULL deref after a dongle replug) | None. Renga BluetoothSettingsView.cpp:205 `FindItem(...GetFriendlyName())` then `item->SetLabel` with no NULL check | take | a | no | none | MIT |
| #396 be19c23e40 (2) | new driver input/bluetooth_hid | Kernel driver that publishes keyboards, mice and joysticks for BT HID devices through hid_shared. bluetooth_server opens input/bluetooth_hid/control, sends the report descriptor (BLUETOOTH_HID_CREATE) and writes input reports. Second commit fixes a use-after-free on close and free | None. Renga has usb_hid, i2c_hid and others, no BT HID | port: its Jamfile copies hid_shared sources, so match Renga's set (KeyboardDebugLayout.cpp as i2c_hid does; drop MouseReportDecoder.cpp unless Renku #529 from drivers-a is taken; decide whether to build with -DHID_GAMEPAD_EVDEV so BT pads reach evdev/SDL). Check Renga's MousePoller and IsRemoved() paths against this push-fed HIDDevice. No consumer: renku/main has no HID host in bluetooth_server (nothing opens the control node; SDPClient::_NotifyHIDProfile is a trace) | d | yes (src/add-ons/kernel/drivers/input, build/jam/packages/Haiku) | none. Could be driven in QEMU by a test that opens the control node and injects a descriptor and reports (no radio needed). Worth writing | MIT (A. Bernardi; Driver.cpp also M. Lotz, MIT) |
| #1000 e1ea2d242c | bluetooth_server stores | BondStore (bonding rules by key type and auth requirements), KeyVault (link keys in a server-only file per controller), DeviceCache (non-secret device info), SettingsFile (safe writes, `.broken` set aside), with cppunit tests | None. Renga keeps keys in the single paired-devices message (LocalDeviceImpl) | take (staged). Dormant: the stores are linked only into the test lib (`libbluetooth_servertest.so`). bluetooth_server does not use them yet ("starts using them in a later change", not in renku/main as of 25d5ad3271) | d | no | yes: BondStoreTest and DeviceCacheTest (cppunit, UnitTester). Host-independent and runnable in the guest. Renga's harness needs a CE-TEST wrapper or a UnitTester run step | MIT (A. Bernardi; Assisted-by Claude) |
| #1031 ffcbd8c7c3 | build: intel_bluetooth_firmwares package | Packages ibt-11-5 and ibt-12-16 (.sfi/.ddc) from linux-firmware at a pinned commit with SHA-256 checks, for the Intel 8260/8265 (8087:0a2b) | None. Renga h2generic has no Intel bootloader support (no h2intel.cpp). That is Renku #178 in the drivers-a slice | port: only with #178. Replace the build/jam/repositories/Renku line with Renga's repository file (RengaPorts or the Haiku list) and keep the HaikuImage and package_infos lines | d | yes (build/jam) | none | Packaging files MIT. Firmware under Intel's LICENCE.ibt_firmware (binary redistribution allowed unmodified with the notice, no reverse engineering). The package ships the licence. Same footing as the other linux-firmware packages |
| PR 79 (78f6855f8e; 6d9c16473c) | wlan/mediatekwifi | Verbatim import of OpenBSD if_mwx.c 1.38 / if_mwxreg.h 1.22 | Renga: LinuxKPI mt7921e (Linux mt76) claims the same chips; upstream Haiku: none | option (land together with 163/164/470/177/886/64 as one mwx series; not in the default binding) | d | yes (src/add-ons/kernel/drivers/) | none | ISC |
| PR 163 (9023f3a5aa; 68208897e3) | wlan/mediatekwifi | Verbatim update of mwx to 1.46 | as 79 | option (squash into the mwx series) | d | yes | none | ISC |
| PR 164 (d7fac15a07; d1aa89efc9) | wlan/mediatekwifi | Haiku glue (HAIKU_FBSD_WLAN_DRIVER_GLUE, OBSD_WLAN), Jamfile, MSI-only attach; fixes MT7920 firmware choice and a txwi/mbuf leak in mwx_tx(); bgscan off | as 79 | option; the glue needs the opt-in binding hook (section 3) before it may claim anything | d | yes | none | MIT glue, ISC driver |
| PR 177 (7588141544; 0e5a40c74c) | wlan/mediatekwifi | HT20 + QoS receive, RX Block Ack in firmware, whole A-MSDU receive | mt7921e already does HT/VHT/HE, A-MPDU RX reordering (148b321e9d), hw CCMP/GCMP (86691f506b) | option (part of mwx series) | d | yes | none | ISC (header says "Ported-from: Linux v6.18 mt76 ... ISC"; check: current mt76 files carry BSD-3-Clause-Clear, also permissive) |
| PR 470 (9ddf07d0e1, 11 commits) | wlan/mediatekwifi | mwx 1.49, detach method, attach unwind, reset keeps IF running, MCU event/queue fixes, RX hardening (ring index/length bounds), firmware free, group-addressed RX fix (BSS_INFO + sw key), claim MT7922 (+fw) | mt7921e has its own mt76 code; none of these fixes apply to it (different code base) | option (part of mwx series; all fixes are mwx-only) | d | yes | none | ISC; 4c4136d951 also touches build/jam/packages/MediatekWifiFirmwares |
| PR 886 (114fd6fbb5; 98c41f0508) | wlan/mediatekwifi | Claim RZ616 (14c3:0616) as MT7922 | mt7921e already claims 14c3:0616 (imported/mt76/mt7921/pci.c table; manifest data/system/data/linuxkpi/drivers/mt7921e) | option (part of mwx series) | d | yes | none | ISC |
| PR 64 (fdb7f13c5a; 53d894ffe3) | compat/openbsd_network | m_leadingspace, m_prepend_openbsd, pci_intr_disestablish, bus_space_unmap, delay; MCLGETL rounds up to a real cluster size; m_pullup early return | Renga openbsd_network = upstream (no own changes); iwx/iwm use MCLGETL only with exact sizes | option (prerequisite of mwx; land with it). MCLGETL/m_pullup are harmless for iwx/iwm but fix nothing seen there | d | no | none | MIT (Haiku compat) + BSD-3-Clause (m_leadingspace from OpenBSD uipc_mbuf.c) |
| PR 165 (09368be7b7; 401dfe0223) | build / firmware | mediatek_wifi_firmwares package from OpenBSD mwx-firmware-20260309p0 (SHA-256-pinned download), haiku package requires it in regular builds | Renga ships the same MediaTek blobs, newer, for mt7921e: data/system/data/firmware/mt7921e/mt7921e-fw-20261109.tgz (Linux names WIFI_MT7961_*, WIFI_MT7922_*) | option, adapted: do not make `haiku` require it; prefer mapping mwx's names onto Renga's mt7921e firmware (HAIKU_FIRMWARE_NAME_MAP / shared dir) or ship it inside an optional mediatekwifi package. The DownloadFile/DownloadLocatedFile `sha256` argument (build/jam/FileRules) is a separate small `port` worth having (Renga has ChecksumFileSHA256 but no pinned downloads) | d | yes (build/jam/) | none | MediaTek binary firmware licence (redistributable, not open source; same family as the mt7921e blobs); jam MIT |
| PR 302 (340eeac962; 1a6c0e30d4) | build/images | Add mediatekwifi to the regular image driver list | Renga: mt7921e in build/jam/images/definitions/minimum (x86_64) | skip: as is it races mt7921e for the same PCI IDs (first reserve_device() wins, order not defined); replace with an optional package plus the opt-in binding (section 3) | d | yes (build/jam/) | none | MIT |
| PR 471 af7c71aba8 | compat/openbsd_wlan | Send B_NETWORK_WLAN_SCANNED at end of scan so net_server auto-joins with openbsd_wlan drivers | Not in Renga (ieee80211_haiku.cpp:ieee80211_notify_scan_done still `#if 0`); upstream b1d497bb69 (2026-11-16) does the same, only for non-bgscan passes | upstream (b1d497bb69) | a | no | none | MIT |
| PR 471 9062ad2823 | compat/openbsd_wlan | Report ic_bss in IEEE80211_IOC_SCAN_RESULTS when the node table lost it | Missing in Renga and upstream (ieee80211_haiku.cpp:wlan_control, IEEE80211_IOC_SCAN_RESULTS) | take (after upstream 6d63416465, which makes SIOCS80211SCAN start bgscans that flush the table, making this more needed) | a | no | none | MIT |
| PR 471 a9d0b81e21 | compat/openbsd_wlan | Ignore deauth/disassoc whose BSSID is not ic_bss (STA) | Missing in Renga and upstream (ieee80211_input.c:ieee80211_recv_deauth/ieee80211_recv_disassoc) | take (depends on 176's context) | a | no | none | ISC (OpenBSD net80211), change under __HAIKU__ |
| PR 175 (de56ec06fe; f8e1a6a5d0) | compat/openbsd_wlan | IEEE80211_IOC_MLME DEAUTH/DISASSOC sends the frame before clearing the SSID; zero-inits mlme (short i_len read uninitialised stack) | Missing in Renga/upstream (ieee80211_haiku.cpp:wlan_control, IEEE80211_IOC_MLME only clears NWID) | take | a | no | none | MIT |
| PR 176 (f0f03e02ea; 28c3d32468) | compat/openbsd_wlan | Disassoc received in AUTH state -> authenticate again instead of sending an unauthenticated assoc | Missing in Renga/upstream (ieee80211_input.c:ieee80211_recv_disassoc) | take | a | no | none | ISC, under __HAIKU__ |
| PR 174 (6cc4d786e8; 8729b3098e) | compat/openbsd_wlan | Keep WPA/RSN settings and PSK when the same SSID is set again (wpa_supplicant retry otherwise scans forever) | Missing in Renga/upstream (ieee80211_haiku.cpp:wlan_control, IEEE80211_IOC_SSID) | take | a | no | none | MIT |
| PR 173 (2334b0e9b2; cd50632b62) | compat/openbsd_wlan | Run if_watchdog once a second (OpenBSD if_slowtimo): auth/assoc timeouts and iwx/iwm TX-timeout recovery | Missing: nothing in Renga calls ifp->if_watchdog (git grep: only iwx/iwm assign it; ieee80211.c/ieee80211_output.c set if_timer=1 that never counts down) | take (hardware test on Intel iwx/iwm first: their TX-timeout recovery runs for the first time) | a | no | none | ISC + MIT |
| PR 166 (dce209f67f; 0250a5ddea) | compat/openbsd_wlan | Bound SSID/key lengths from userland in wlan_control | Renga has upstream 250a23be5d (SSID i_len, i_nwid_len, i_key_len <= sizeof(i_psk)); still missing: `ireq.i_len < sizeof(ieee80211_haiku_join_req)` and `i_key_len <= ireq.i_len - sizeof(req)` (heap over-read of the calloc'd request) | port (only those two checks) | a | no | none | MIT |
| #499 b3c304bf1a | freebsd_network mbuf | m_free() deletes the m_tag chain of every M_PKTHDR mbuf, not only M_NOFREE ones (about 42 MB leaked per GB of Wi-Fi traffic) | Renga has the bug (`mbuf.c:m_free`, `(M_PKTHDR\|M_NOFREE)` test). Upstream fixed it in bb992ef3e1, which is not in Renga | upstream (bb992ef3e1) | a | no (compat; LinuxKPI Wi-Fi uses it) | none | MIT |
| #483 7518319217 | freebsd_network | compat_send() frees the mbuf on its two early returns | Renga has the leak (`device_hooks.c:compat_send`). Upstream fixed it in b96eb67dce (uses m_free) | upstream (b96eb67dce) | a | no | none | MIT |
| #482 29ba7a959a, 2891b08580 | freebsd_network | compat_close() stops wired NICs (IFF_UP off + SIOCSIFFLAGS, drains receive_queue); if_detach() frees the multicast list and if_addr, and purges ifq_drv | Renga `if.c:if_detach` has only the drain and ifq_uninit (plus Renga's double-destroy fix from 975c0effc4); `device_hooks.c:compat_close` only calls wlan_close. Upstream: neither | port (both; keep Renga's if_detach comment and its lock handling) | a | no | none | MIT |
| #395 b701997a66 | freebsd_network USB | usbd_xfer_set_stall() works: the next submit waits 50 ms, sends CLEAR_FEATURE(HALT), then queues | Renga `usb.cpp:usbd_xfer_set_stall` is still `// Not needed?`. Upstream is the same | port (apply after #305) | b | no | none | MIT |
| #305 92ff37ac2b, 6b86d78e24, 925977a925 | freebsd_network USB + ehci | Empty bulk transfers complete after 100 ms instead of reaching the HCD; the frame index is checked against max_frame_count; EHCI refuses a transfer with no descriptor | Renga `usb.cpp:usbd_xfer_set_frame_data` checks `nframes`; `ehci.cpp:EHCI::FillQueueWithData` uses a NULL firstDescriptor. Upstream is the same | port (all 3; ehci goes to the USB batch) | b | ehci.cpp: busses/usb (kernel add-on, not on the list) | none | MIT |
| #400 1a7296bccb | freebsd_network | Aligns struct cv's storage to pointer size (an ARM fault in ConditionVariable::Init) | Renga `compat/sys/condvar.h` has the unaligned char array. Upstream is the same | take | a | no | none | MIT |
| #130 e96304d5ea | freebsd_network taskqueue | taskqueue_thread_enqueue() reschedules when called from thread context (up to 100 ms latency on deferred work otherwise) | Renga `taskqueue.c:taskqueue_thread_enqueue` always uses B_DO_NOT_RESCHEDULE. net80211's ic_tq uses it, so this covers mt7921e too | take | a | no | taskqueue_wakeup_test.py (host) | MIT |
| #199 21a0ea25d0 | freebsd_network condvar | cv_timedwait() returns EWOULDBLOCK on timeout, as on FreeBSD | Renga `condvar.cpp:cv_timedwait` returns B_TIMED_OUT. Renga's `linuxkpi/haiku/lkpi_sema.c:_sema_timedwait` feeds the result through lkpi_errno_from_haiku(), so check that mapping before porting | port (check the LinuxKPI sema mapping) | a | no (LinuxKPI depends on it) | none | MIT |
| #199 d8cbb50d7f | freebsd_network bus | bus_setup_intr() with both a filter and a handler runs the handler thread when the filter returns FILTER_SCHEDULE_THREAD | Renga `bus.cpp:bus_setup_intr` installs only the filter when one is given (the handler is dropped). No current Renga driver passes both | port (with athp; Renku's bus.cpp also has #134's continuePolling) | d | no | none | MIT |
| #199 29414c4f5f | freebsd_network atomic | atomic_cmpset_64/_long, atomic_load_acq_long, atomic_set_long/clear_long | Missing in Renga `compat/machine/atomic.h`. Renga's atomic_set_32 is already an OR (1b143de253), so Renku's comment there is wrong for Renga | port (with athp; drop the comment) | d | no | none | MIT |
| #199 43aaca4076 | freebsd_wlan | start_wlan() passes a zeroed BSSID instead of NULL to ic_vap_create() | Renga `ieee80211_haiku.cpp:start_wlan` passes NULL | take | a | no (LinuxKPI vap create path) | none | MIT |
| #199 da1cf19728 + #230 453f23311d | freebsd_wlan ioctl | IEEE80211_IOC_SCAN_RESULTS returns entries for the requested SSIDs, the vap's desired SSID and the current BSS first, so wpa_supplicant's 24 KB buffer finds its network in crowded areas | Renga `ieee80211_ioctl.c:ieee80211_ioctl_getscanresults` uses plain scan-cache order. Renga's band preference (setmlme_assoc_sta) also iterates the cache, but does not depend on the result order | port (both together, into Renga's band-preference ioctl.c) | a | no (LinuxKPI Wi-Fi uses net80211) | none | BSD-2 (net80211) |
| #197 0bc6c6ad0f, c1d829793b, 3f448a44f4, 819a36d7ed | freebsd_network arm64 | Enable freebsd_network on arm64, generic bus.h, bpf stub; plus a Renku ledger doc | 3 of 4 already in Renga (upstream). The 4th is Renku's own UPSTREAM.md | have (upstream); doc skip: Renku-specific | – | build/jam (images) | – | MIT |
| #62 958a6ba1f5 | freebsd_network pci | pci_enable_busmaster() also sets bus mastering on every upstream bridge, as Linux pci_set_master does | Renga `pci.cpp:pci_enable_busmaster` sets the device bit only. Renga's LinuxKPI `pci_set_master()` calls it (linux/pci.h:534), so this also covers mt7921e | port (O(n) walk of get_nth_pci_info per level; log once) | a | no | none | MIT |
| #134 774d6bb921 | freebsd_network + net80211 | Hooks and fixes for a hardware-CCMP driver: IF_DRAIN of receive_queue in if_free_inplace, no IF_ADDR_LOCK_INIT in if_attach, bus_continue_intr, vap_pkt_send_dest returns the driver's error, open-auth TX retry x2, drain of the state task after MLME leave, weak renku_crypto_enter/leave and CCMP HW hooks, rijndael FULL_UNROLL | Renga fixed the double *destroy* differently (975c0effc4) but still calls IF_ADDR_LOCK_INIT twice (`if.c` lines 183 and 338). `if_free_inplace` does not drain; `ieee80211_output.c:ieee80211_vap_pkt_send_dest` returns 0. No auth retry, no MLME drain | port (the generic parts: receive_queue drain, single lock init, send_dest error, MLME-leave drain); the CCMP and crypto-lock hooks only with #136 | a (+d) | no (net80211 is under LinuxKPI Wi-Fi) | receive_queue_lifetime_test.py (host) | MIT / BSD-2 |
| #129 28978f93a2 | net80211 sta | Accepts a retried (re)assoc response whose seqno matches the auth response's (TP-Link Deco; about half of joins failed) | Renga `ieee80211_sta.c:sta_input` always runs ieee80211_check_rxseq | port | a | no (LinuxKPI Wi-Fi path) | assoc_resp_seqno_test.py (host) | BSD-2 + MIT |
| #129 6d8a82e2be | net80211 output | 802.11h Power Capability in dBm (halved) and real Supported Channels tuples | Renga `ieee80211_output.c:ieee80211_add_powercapability` and `ieee80211_add_supportedchannels` are the old code | port | a | no | doth_elements_test.py (host) | BSD-2 + MIT |
| #128 1c5aafbeaf | net80211 scan_sw | Outbound traffic pauses only background scans, so a requested scan while connected ends with its "scan done" event (BNetworkDevice::Scan hang) | Renga `ieee80211_scan_sw.c:cancel_scan` pauses any scan | port | a | no | scan_traffic_pause_test.py (host) | BSD-2 + MIT |
| #128 fcfc4e2626 | net80211 ioctl | SIOCSIFMEDIA keeps the configured mode and takes only the option bits, so wpa_supplicant cannot pin iv_des_mode to the current band | Renga `ieee80211_ioctl.c:ieee80211_ioctl` (SIOCSIFMEDIA) passes the request through. This interacts with Renga's band preference (62a6c74185, 32c6ef1b6f): a pinned 11g mode would undo a 5 GHz steer | port (test with band preference on mt7921e) | a | no | media_request_test.py (host) | BSD-2 + MIT |
| #597 cc2016f117, dfc1400e88 | openbsd_wlan net80211 | Roaming with hysteresis: EWMA RSSI of the current AP only from its own frames, an 8-unit margin in 2 scans, a 30 s hold-down, weak/lost-AP rules, one RSSI scale | Renga's openbsd_wlan (iwm idualwifi7260, iwx iaxwifi200) roams on the strongest single beacon. Renga's band preference is freebsd_wlan only, so they do not overlap | port (behaviour change for iwm/iwx; consider a switch) | d | no | roam_logic_test.c/.py (host) | ISC (OpenBSD) + MIT |
| #584 8bc7f7c4cc | openbsd_wlan + UI + mwx | Reading the scan results no longer starts a bgscan; IEEE80211_IOC_SCAN_REQ starts one; NetworkStatus and the preferences request a scan at most every 30 s | The openbsd_wlan part is upstream 6d63416465 ("Don't run scans every time nodes are fetched"), not yet in Renga. The UI part touches Renga's own NetworkStatus (b83f7fdb0e) and InterfaceView. The mwx part belongs to the mediatek row | upstream (6d63416465) for the compat part; port the UI scan request into Renga's NetworkStatus | a (+c-ish UI) | no | none | ISC/MIT |
| #544 2d39e9a49f | freebsd_wlan + usb_webcam | Turns off TRACE_WLAN (one dprintf per wlan_control ioctl) and one UVC debug line | Renga and upstream both still `#define TRACE_WLAN` (`ieee80211_haiku.cpp:65`) | take | a | no | none | MIT |
| #474 19ee32ee04 | NetworkStatus, Network prefs | One menu entry per SSID | have: Renga 936b689289 (WirelessNetworkGroups.h, groups by SSID and security, plus a "Show each access point" option), which is richer | have (936b689289) | – | no | Renga's wifi_test groups_* | MIT |
| #474 87bd605eac | Network prefs | Match menu items by BSSID, update them in place, leave an open menu alone, delete removed items, no skipped index | Renga `InterfaceView.cpp:_Update` (lines 415-435) matches with operator== (which includes signal), RemoveItem() without delete, and skips the item after a removed one | port (adapt to Renga's group entries) | c | no | none | MIT |
| #1062 c210747e90 | freebsd_iflib | iflib_irq_free() clears ii_tag/ii_res so a repeated free is a no-op | Renga `iflib.c:iflib_irq_free` does not clear them. Upstream is the same | take | a | no | none | BSD-3 (FreeBSD dad9bc4bc871) |
| #1063 8889e6cb7d | freebsd_iflib | Removes the legacy/MSI IRQ before the queues are freed (detach and the attach-failure path) | Renga `iflib.c:iflib_free_intr_mem` frees the IRQ after the queues. Upstream is the same | take | a | no | none | BSD-2 |
| #1064 4d2b33744f | freebsd_iflib | iflib_msix_init() returns 1 vector on the legacy fallback | Renga `iflib.c` line 6798 sets only `scctx->isc_vectors = 1` | take | a | no | none | BSD-2 |
| #1065 f3d1c22a3f | freebsd_iflib | callout_drain(ifr_watchdog) in iflib_tqg_detach | Missing in Renga `iflib.c:iflib_tqg_detach` | take | a | no | none | BSD-2 |
| #1074 ec0e3d8ec7 | ipro1000 + compat atomic | em(4) recovers from the 82574 PHY hang (2 timer samples, then an iflib reset); atomic_readandclear_32 returns the old value | Renga `if_em.c` has no phy_hang handling. Renga `compat/machine/atomic.h:21` defines atomic_readandclear_32 as `atomic_set()`, which returns void in Haiku: a real latent bug | port (the atomic.h line is a take on its own; the em part is FreeBSD 81d5356799a1) | a | drivers/ (ipro1000) | none | BSD-2 |
| #1066 86068124cd | freebsd_iflib + ipro1000 | IFDI_INIT can fail (iflib_init_failed); em_reset/e1000_reset_hw errors propagate | Missing in Renga. Its hunks rely on #1074 (phy_hang_count) and on Renku's ef07db60b3 (EM_LINK_STATE_*_RESET_PENDING, not in Renga) | port (after #1074; drop the RESET_PENDING context) | a | drivers/ | none | BSD-2 |
| 123d72191d (dd4c1fd9c7), compat part | freebsd_network, freebsd_wlan, openbsd_* | copyin/copyout refuse kernel ranges; compat_control gives drivers a kernel ifreq copy and user_memcpy for stats; key reads and WLAN up/down are root-only; openbsd_wlan checks i_data is user and SIOCS80211 is privileged (GHSA-6x3v-ccg6-mwff) | Upstream took the privilege parts: 3fdb16b75c (freebsd_wlan), cbe073b1d9 (openbsd_wlan), 5adafe52cd (internal ioctls), none of them in Renga. Upstream did not take the copyin/copyout range check or the kernel ifreq copy. Renga `compat/sys/systm.h` copyin/out = user_memcpy | upstream (3 commits) + port (copyin/out range check, kernel ifreq in compat_control). The graphics/input part goes to the graphics/input areas | a | no for compat; the rest of the commit touches drivers/graphics and drivers/input (protected) | none | MIT |
| #200 (57cc084b0d … f62bb67ead, 15 commits) | atheros10kwifi (new) | athp(4): ath10k on net80211 for QCA988X/QCA6174/QCA99X0, plus Haiku glue and 12 fixes | Renga and upstream have no ath10k driver | take (with #199's compat prerequisites, #283, the three fixes below) | d | drivers/ + build/jam | none | ISC (165 files), BSD-2 (4 linuxkpi-derived headers), MIT glue |
| #283 476881f0f0 | atheros10kwifi | Deletes old BSS peers before joining a new BSS | n/a (athp only) | take (with #200) | d | drivers/ | none | ISC |
| 9a6be56948 | atheros10kwifi | Key-update drain reads the pending count without the (possibly destroyed) HTT TX lock | n/a | take (with #200) | d | drivers/ | none | ISC |
| 65a6308564 | atheros10kwifi | athp_alloc_list sets br_count so detach frees the mbufs (a panic on reload) | n/a | take (with #200; after c6fe731c3a) | d | drivers/ | none | ISC |
| c6fe731c3a | atheros10kwifi | _athp_free_buf() clears the freed mbuf pointer | n/a | take (with #200) | d | drivers/ | none | ISC |
| #607 0d3e39f7e4, 265382d6ec + #722 3fe922d60a | build | atheros10kwifi in the image (x86_64), the atheros10k_wifi_firmwares package (QCA6174 hw3.0 fw-4, board-2/board.bin from linux-firmware, pinned with SHA-256) | Renga ships mt7921e firmware as a tgz in data/system/data/firmware. No Renga repository named "Renku" (Renga has RengaPorts) | port (with #200; Renga repository and Renga firmware layout) | d | build/jam | none | Qualcomm ath10k firmware licence (redistributable binary) |
| #500 7e4a5b3736, #501 274466fe3d, #502 ad57e4b3b0, #503 ef7b14b1b3, #504 6c484be1a2, #505 3bdc33deb3 + 11c8e5b1ff + 618c19e2cb, #782 d120f1588a | realtekwifi RTL8723BS (SDIO) | RTL8723B chip, IQK, DIG, thermal power tracking, rtwn over SDIO, RX/TX path, attach, receive watchdog (Bay Trail tablets, tested on a Teclast X98 Air III) | Renga's realtekwifi has no 8723B and no SDIO. It needs #277 and Renku's SDIO support in mmc/sdhci (sdio_rw_direct/extended in mmc.h; Renga's mmc.h has no SDIO I/O), which is in another slice | take later (only after the SDIO mmc/sdhci work is taken) | d | drivers/ | none | rtw88-derived files GPL-2.0 OR BSD-3-Clause (use under BSD-3); glue MIT; attach ISC |
| #505 f866000c80 | realtekwifi rtwn | RSSI in the half-dB units net80211 expects (shown signal was half) | Renga `if_rtwn_rx.c:rtwn_rx_common` line 372 `rxs.c_rssi = rssi - rxs.c_nf`. This also feeds Renga's band-preference dBm conversion | port (alone; verify with a real RTL8188/8192 device) | a | drivers/ | none | MIT (johnrash patch) |
| #277 d431cfbf17 | freebsd_network sdio | An sdio bus for FreeBSD drivers on top of the mmc bus manager (freebsd_sdio.a) | No SDIO bus in Renga's compat layer, and no SDIO I/O in Renga's mmc interface | take later (with the SDIO mmc/sdhci work and RTL8723BS) | d | no (needs headers/private/drivers mmc.h changes) | none | MIT |
| #497 ce4fb5ee17, d669a988ca | build | realtek_rtw88_wifi_firmwares package (rtw8723b_fw.bin from linux-firmware, GitLab mirror) | none | take later (with RTL8723BS) | d | build/jam | none | rtlwifi firmware licence (redistributable) |
| #159 e6545b20c8 … 4655ebbc9c (5) | brcmfmac (new) | Native FullMAC SDIO driver for the Raspberry Pi 4/400 CYW43455/6 on the BCM2835 Arasan controller, plus VideoCore mailbox GPIO | none. arm64 Raspberry Pi only | skip: arm64 Raspberry Pi 4 hardware that Renga does not target; revisit if Renga ships arm64 | d | drivers/ | none | brcmf.cpp/brcmfmac.h ISC (bwfm), rest MIT |
| #136 2a599aa484, 6502d6429f | broadcom43xxn (new) | brcmsmac-based 802.11n driver for BCM43224 (14e4:4353, MacBook7,1), WPA2 HW CCMP, A-MPDU, HT40; does not claim BCM4313; bundles bcm43xx firmware | Renga's broadcom43xx (bwi) drives only b/g. No BCM43224 support. A LinuxKPI brcmsmac port would be the Renga-style alternative | take (needs #134's CCMP hooks) except renku_vpaes.S: Apache-2.0, architect decision (or build without the vpaes path) | d | drivers/ + build/jam + data/ | 8 host tests (edca, frame_control, rate_control, …) | ISC (40), MIT (52), Apache-2.0 (1: vpaes from OpenSSL); Broadcom firmware licence |
| #463 fd0d40b071, #464 9ca3485f6e | hyperv_netvsc (new) | Hyper-V synthetic NIC: NVS/RNDIS bring-up, then the data path and device publishing | Renga and upstream have the hyperv VMBus bus manager but no netvsc. Renku also has hyperv barrier/order fixes (a548aa5077, 70638bf6c6) in the kernel slice | take (with those VMBus fixes) | d | drivers/ + build/jam/packages | none | MIT |
| #1009 e390570ebd, 0ecd09bfcb | statusled, mars_status_led | Drives the Milk-V Mars (riscv64) green LED from network traffic or CPU frequency | none | skip: riscv64 board-specific (Milk-V Mars) | – | drivers/gpio + build/jam | none | MIT |
| #792 (16 commits) | gcc15 build fixes | gcc 15 warnings and errors (aironetwifi, net80211 IEEE80211_CRYPTO_MODULE_ADD, libiconv, …) | 15 of 16 are already in Renga (upstream). The remaining one is Renku's ledger doc 1a80c7da4e | have (upstream); doc skip: Renku-specific | – | build/jam, kernel (already in) | – | MIT |

## 2. Ranked list (highest value at the lowest risk first)

These are the candidates across the whole area, with their evidence on `origin/ce/main`. Each sub-area's
detailed ranking follows in 2a-2e.

1. **#499 m_free tag leak.** Decision: upstream bb992ef3e1, one line.
   - The bug: `src/libs/compat/freebsd_network/mbuf.c:m_free` deletes the tag chain only for `(M_PKTHDR|M_NOFREE)`.
   - Renga's own mt7921e tags every received frame (`linuxkpi_wlan/imported/linux_80211.c`, `ieee80211_add_rx_params`/`m_tag_alloc`), so it leaks memory per frame today.
2. **#153 socket_aborted race.** Decision: take, 9 lines.
   - The bug: `src/add-ons/kernel/network/stack/net_socket.cpp:socket_aborted` (l.849-870) does not re-check `socket->parent` under the parent's lock, which allows a double removal or double release.
   - Renga's abortive close (efd6464abe) makes RST-driven aborts more common.
3. **#937 DNS answer bounds.** Decision: take, applies cleanly.
   - The bug: `src/system/libnetwork/netresolv/net/getaddrinfo.c:getanswer` is the vulnerable pre-image, so a malicious DNS reply causes an out-of-bounds read in any process.
4. **Upstream TCP/IP hardening batch, then the #931/#912 remainders.**
   - Upstream batch: 1a24ddffa6, 649025b545, 14dee8615e, 80efdad9de, 1274f9f191, c82b8b8b94, 32ba344852, 61308a9ca6, 735cb6e8a8, f20304dfa7, 28aef0e5a3, 0fa4a75180, c5452266b7.
   - Remainder: divide by zero in `TCPEndpoint.cpp:_UpdateReceiveBuffer` (l.1515), which a local program can trigger as a kernel panic with a large SO_RCVBUF.
   - Remainder: the peer's window shift is not capped in `tcp.cpp:process_options` (l.218). This is a remote undefined shift.
   - Remainder: the `min` length copies in `socket.cpp:_user_getsockopt`/`_user_recvmsg`.
5. **#166 openbsd_wlan join request.** Decision: port two checks.
   - The bug: `openbsd_wlan/net80211/ieee80211_haiku.cpp:wlan_control` (HAIKU_JOIN) has no minimum `i_len` and no `i_key_len <= i_len - sizeof(req)` check, so the kernel over-reads its heap.
6. **#881 + #950 DHCP hardening.** Decision: port, one commit.
   - The bug: `src/servers/net/DHCPClient.cpp:dhcp_message::NextOption` takes the option size off the wire unchecked, and `_ParseOptions` reads 4 bytes from any option. A rogue DHCP server can crash net_server.
7. **#483 compat_send leak.** Decision: upstream b96eb67dce.
   - The bug: `freebsd_network/device_hooks.c:compat_send` has two early returns that do not free the mbuf.
8. **#880 + #1254 + 877cba1cd3 HTTPS through a proxy.** Decision: port.
   - The bug: `libnetapi/ProxySecureSocket.cpp:BProxySecureSocket::Connect` requires `sscanf` to return 2 for a single assignment, so it always fails. It also does no hostname verification.
   - `libnetservices/HttpRequest.cpp:_ProtocolLoop` tunnels to the proxy itself.
9. **#878 cookies.** Decision: take.
   - The bugs: `NetworkCookie.cpp:_CanBeSetFromDomain` does pointer arithmetic with a negative offset, an out-of-bounds read.
   - `NetworkCookieJar.cpp:Unflatten` loops forever on a last line with no newline.
10. **#1270 one-liner, then the #1206/#1213 remainders.** Decision: port.
    - The bug: `freebsd_wlan/net80211/ieee80211_ioctl.c:getstainfo_common` (l.494) copies `off` bytes past the caller's buffer.
    - `NetworkAddress.cpp:_ParseLinkAddress` overflows on inputs of 117 to 128 octets, which upstream's fix still misses.
11. **#1251, #1250, #1249 datalink and tunnel error paths.** Decision: take; all three apply cleanly.
    - The bugs: `link.cpp:LinkProtocol::Bind`, `ipv6_datagram.cpp:ipv6_datalink_init`, `loopback_frame.cpp:loopback_frame_uninit` and `tunnel.cpp:tunnel_init`.
12. **#1130 DHCP negotiator deadlock.** Decision: port.
    - The bug: `DHCPClient.cpp:_Negotiate` (l.660/667) waits on `SendMessage` with a reply.
13. **#130 taskqueue wakeup and #128 net80211 scan/media.** Decision: take/port.
    - The bugs: `taskqueue.c:taskqueue_thread_enqueue` and `ieee80211_scan_sw.c:cancel_scan`.
    - `ieee80211_ioctl.c` SIOCSIFMEDIA lets wpa_supplicant pin the band, which undercuts Renga's band preference.
14. **iflib #1062-#1065 and the `atomic_readandclear_32` line from #1074.** Decision: take.
    - The bugs: `freebsd_iflib/iflib.c`, and `compat/machine/atomic.h:21`, which maps `atomic_readandclear_32` to the void `atomic_set()`.
15. **Bluetooth #315, #1057, #481, then #252, #582 and #999.** Decision: take/port.
    - Bugs reachable from the air: `headers/private/bluetooth/SDPBuffer.h:ReadElement` (stack VLA sized from a remote length) and `LocalDeviceImpl.cpp:InquiryResult` (no length bound).
    - `RemoteDevice.cpp:Connect` writes a uint32 into a uint16 on the stack.
    - The `BT_REQ_CONN_STATE` handler dereferences a NULL device.
16. **Smaller fixes.**
    - #989 launch_daemon network_available.
    - #794 static route restore.
    - #1209 network service settings.
    - #1217 ResolveForDestination.
    - #1197 BNetAddress port.
    - #1208 bracketed IPv6 in the resolver.
    - #1174 pkgman download timeout.
    - The openbsd_wlan fixes 174/176/175/471.
17. **New capabilities for later batches.**
    - Wi-Fi auto-join series #472/#685/#781.
    - IPv6 SLAAC/DHCPv6/DAD #947.
    - Hyper-V netvsc #463/#464.
    - athp QCA6174 #200.
    - broadcom43xxn #136.
    - bluetooth_hid #396 with the #1000 stores.
    - mwx as an option.

### 2a. Network stack, net_server, launch_daemon


1. **#153 socket_aborted re-check** (take, 9 lines). Renga `src/add-ons/kernel/network/stack/net_socket.cpp:socket_aborted`
   (l.849-870) takes parent->lock and removes the child without checking `socket->parent` again. A backlog
   trim or an accept() between the lookup and the lock causes a double list removal and a double release.
   Renga's abortive close (efd6464abe) makes RST-driven aborts more common.
2. **Upstream network-hardening batch** (upstream): 1a24ddffa6, 649025b545, 14dee8615e, 80efdad9de, 1274f9f191,
   c82b8b8b94, 32ba344852, 61308a9ca6, 735cb6e8a8, f20304dfa7, 28aef0e5a3, 0fa4a75180, c5452266b7. Evidence:
   - Renga `tcp.cpp:tcp_receive_data` l.705 checks only `headerLength < sizeof(tcp_header)`;
   - `tcp.cpp:process_options` SACK case has `size >= option->length` only;
   - `net_socket.cpp:add_ancillary_data` l.223 has no cmsghdr-fits check;
   - `ipv4.cpp:reassemble_fragments` has no MAX_HASH_FRAGMENTS check;
   - `ipv4.cpp:StaleTimer` removes and deletes unconditionally;
   - `ipv4.cpp:ipv4_send_data` l.1841 does not call put_route.

   This batch covers most of #931, #912, e7c1c7e662 and part of 14cf2510d5.
3. **#912 / #931 remainders** (port, about 10 lines):
   - `TCPEndpoint.cpp:_UpdateReceiveBuffer` l.1515: `maxSegmentShifted` can be 0, a divide by zero (kernel panic).
     An unclamped SO_RCVBUF raises fReceiveWindowShift to 14, and `fReceiveMaxSegmentSize >> 14 == 0`.
   - `tcp.cpp:process_options` l.218: the peer's window shift is not capped at TCP_MAX_WINDOW_SHIFT and is
     used as `fSendWindowShift` (TCPEndpoint.cpp l.1614). This is reachable remotely.
   - Option `size < 2` check.
   - `socket.cpp:_user_getsockopt` l.1354 and `_user_recvmsg` l.1228: copy `min(length, user length)` (on top
     of c82b8b8b94).
   - Fragment `DeleteRemoved()` instead of upstream's hash-membership test, which still reads the freed packet.
4. **#1251, #1250, #1249 datalink/tunnel error paths** (take, all apply cleanly, small). Evidence:
   - `link.cpp:LinkProtocol::Bind` l.175 returns without `put_device_interface`;
   - `ipv6_datagram.cpp:ipv6_datalink_init` l.1000 leaks the handler;
   - `loopback_frame.cpp:loopback_frame_uninit` l.98 unregisters type 0;
   - `tunnel.cpp:tunnel_init` deletes devices still in gDevices.
5. **#937 getaddrinfo getanswer() bounds** (take, applies cleanly, 12 lines). Renga
   `src/system/libnetwork/netresolv/net/getaddrinfo.c:getanswer` is identical to the vulnerable pre-image. A
   malicious DNS answer causes an out-of-bounds read in every process.
6. **14cf2510d5 remainder** (port, medium):
   - SO_SNDBUF/SO_RCVBUF clamp in `net_socket.cpp:socket_set_option` l.1605/1612. Renga's own QUIC test
     (836867b51a) needs 1 MiB / 1.25 MiB, and 2 MiB still covers it; keep the maximum at 2 MiB or more.
   - UnixBufferQueue constructor clamp: `UnixStreamEndpoint.cpp` l.305 passes the raw buffer_size to UnixFifo.
     It is a Renga AF_UNIX component, so merge it in, mindful of the EMSGSIZE rule in a220f5823b.
   - `ipv4.cpp:get_multicast_interface` reference leak (l.1046 TODO), and multicast group/source limits.
   - ARP cache cap and learning only for us (`arp.cpp:handle_arp_request` learns from any request).
   - Fragment memory cap and no timer restart.
   - loopback_frame_init err3.
7. **e7c1c7e662 remainder plus its test** (port, after the upstream commits):
   - routes.cpp `user_copy_address` user-range and `sa_len < 2` checks;
   - root for SIOCSIFMTU/SIOCSIFMEDIA/SIOCSPACKETCAP/SIOCSDRVSPEC as an explicit list;
   - net_ioctl_permissions_test.

   Do not take the IOC_IN blanket rule.
8. **#881 + #950 DHCP hardening** (port as one commit, about 200 lines in net_server). Renga
   `src/servers/net/DHCPClient.cpp:dhcp_message::NextOption` takes `size = cookie.next[1]` with no check
   against bytesLeft, and `_ParseOptions` reads 4 bytes from options of any length. A rogue DHCP server can
   crash net_server.
9. **#1130 DHCP negotiator deadlock** (port). Renga `DHCPClient.cpp:_Negotiate` l.660/667 waits for replies
   while NetServer can be waiting for the looper. Adapt it without #947's resolver-source fields.
10. **#989 launch_daemon network_available** (take, applies cleanly). Renga
    `src/servers/launch/NetworkWatcher.cpp:NetworkWatcher::NetworkAvailable` tests flags only.
11. **#794 static default route restore** (take). Renga NetServer has no B_NETWORK_INTERFACE_CHANGED handling.
12. **#472 + #685 + #781 Wi-Fi auto-join series** (port, after checking against Renga's band preference).
    Renga `AutoconfigLooper.cpp:_NetworkMonitorNotification` l.197-203 never resets fJoiningNetwork, so a
    failed auto-join is never retried until net_server restarts.
13. **#947 IPv6 SLAAC/DHCPv6/DAD** (port, new capability, large; a later batch with its own QEMU test).

Not ranked: #143 (have); #976, #888, #889 (skip).


### 2b. Network Kit (libnetapi, libnetservices, TLS, cookies)


1. **#880 + #1254 + 877cba1cd3: HTTPS through a proxy.** As it stands, proxied HTTPS cannot work in Renga, and hostname verification is skipped on that path.
   - Evidence, `origin/ce/main`: `src/kits/network/libnetapi/ProxySecureSocket.cpp:BProxySecureSocket::Connect` requires `sscanf` to return 2 for a format with one assignment, so it always returns B_BAD_DATA.
   - It then calls `_SetupConnect()` with no host, so `X509_VERIFY_PARAM_set1_host` is never set.
   - `src/kits/network/libnetservices/HttpRequest.cpp:BHttpRequest::_ProtocolLoop` resolves the proxy as the peer for SSL as well.
   - Moderate size, user-space only.
2. **#878: cookies.**
   - Evidence: `NetworkCookie.cpp:BNetworkCookie::_CanBeSetFromDomain` reads before the string when the cookie domain is longer than the request host.
   - `IsValidForPath` sends /foo cookies to /foobar.
   - `NetworkCookieJar.cpp:BNetworkCookieJar::Unflatten` loops forever on a jar whose last line has no '\n' (WebPositive loads the jar at start).
   - Small, with tests.
3. **#1206 remainder: BNetworkAddress `_ParseLinkAddress` overflow.**
   - Evidence: `NetworkAddress.cpp:BNetworkAddress::_ParseLinkAddress` builds `uint8 linkAddress[128]` and passes it to `SetToLinkLevel`, which copies up to 128 bytes after the 12-byte sockaddr_dl header. Upstream's new `length > sizeof(fAddress)` check allows that.
   - `Unflatten` trusts ss_len (net_server unflattens addresses from any application's message).
   - Take the upstream pair first, then the remainder and the fuzz-derived test.
4. **#1270 + #1213 remainder: wireless record validation.**
   - Evidence: `freebsd_wlan/net80211/ieee80211_ioctl.c:getstainfo_common` (l.494) clamps to `i_len` but copies out at `i_data + off`.
   - `NetworkDevice.cpp:get_scan_results/get_scan_result/get_station` trust isr_len/isi_len and strlcpy unterminated SSIDs.
   - Applies to the FreeBSD-compat Wi-Fi drivers, not LinuxKPI.
5. **#950 HTTP half.** Evidence: `HttpRequest.cpp:BHttpRequest::_MakeRequest` uses unchecked `strtol` for the chunk size. Tiny.
6. **#1174: request timeout and pkgman stall.** Evidence: `NetworkRequest.cpp:BNetworkRequest::SetTimeout` is a no-op before Run(), and `src/kits/package/FetchFileJob.cpp:FetchFileJob::Execute` sets no timeout. Small, with a loopback test.
7. **#1209: network service settings.** Evidence: `NetworkSettings.cpp:BNetworkServiceSettings::BNetworkServiceSettings(const BMessage&)` never reads "disabled", `kInterfaceNetworkTemplate` has no terminator (the adapter reads past the array), and the MAC is formatted `%2x`. Tiny, with a test.
8. **#1217 ac471478bf: ResolveForDestination.** Evidence: `NetworkAddress.cpp:BNetworkAddress::ResolveForDestination` does `memcpy(&fAddress, route->source, ...)` with no NULL check. Tiny.
9. **#1197: BNetAddress service port byte order.** Evidence: `NetAddress.cpp:BNetAddress::SetTo(const char*, const char*, const char*)`. One line, breaks CodyCam FTP.
10. **#1208: bracketed IPv6 in the resolver.** Evidence: `NetworkAddressResolver.cpp:BNetworkAddressResolver::SetTo` passes `[::1]` to getaddrinfo. Small, with a test.
11. **#1216: Scan timeout.** Evidence: `NetworkDevice.cpp:BNetworkDevice::Scan` waits with no limit. Small.
12. **#879: libnetservices2 HTTP parser.** Evidence: `libnetservices2/HttpParser.cpp:HttpParser::ParseFields` (`std::stol` on Content-Length) and the chunk-size `std::stoll` accept negative values, and the decompressed body is unbounded. Larger (about 300 lines) and stricter, so test HaikuDepot against real servers.
13. **#1210 port: R5 classes.** Evidence: `NetBuffer.cpp:BNetBuffer::AppendMessage` (l.222) appends `&flattenedData`, `RemoveMessage` always fails, and `Archive` stores free space. Low use.
14. **Upstream picks (decision "upstream").** e6705d2831 + 08065e7274 (#1185), a207963f5c + 6e232d4fd4 (#1207), 4e20a3523f + 26dd6a7ee1 (base for #1206), 4e373073ca (#1213), 13f94dc856 (#1214), 7b4598838a (#1024; real use-after-free on reconnect), fd7e76eae0, 3b68db5f6a. Take 219c329333 only with its inverted `IsValid()` check fixed.
15. **#1215 / #1212: socket copy constructors.** Real double free on copying a BSecureSocket; the decision is deferred to the architect (see Notes).


### 2c. Bluetooth


1. **#315 conn state** (take, 2 small commits, userland). Evidence: origin/ce/main
   src/servers/bluetooth/BluetoothServer.cpp:BluetoothServer::MessageReceived case BT_REQ_CONN_STATE
   (`rd->conn_state` with rd possibly NULL, `bdaddr` uninitialized). src/kits/bluetooth/RemoteDevice.cpp:
   RemoteDevice::GetConnectionState (no "hci_id", FindUInt8 result unchecked).
2. **#1057 prefs crash** (take, 1 commit). Evidence: src/preferences/bluetooth/BluetoothSettingsView.cpp:
   BluetoothSettingsView::MessageReceived line 205, FindItem() result dereferenced.
3. **#901 header hygiene** (take, 2 lines; build check). Evidence: headers/os/bluetooth/RemoteDevice.h:12.
4. **#481 libbluetooth** (take). Evidence: src/kits/bluetooth/RemoteDevice.cpp:RemoteDevice::Connect
   lines 222 and 230 (a uint32 written through a uint16* and a uint8* on the stack).
   src/kits/bluetooth/CommandManager.cpp:buildCommand (malloc, so reserved fields are random).
   src/kits/bluetooth/LocalDevice.cpp:LocalDevice::LocalDevice (SSP never enabled, so PIN-only pairing
   that gamepads and keyboards without a keypad refuse).
5. **#252 kernel stack fixes** (port, bigger, protected, hardware-only verification). These are memory
   safety bugs reachable from the air. Evidence: headers/private/bluetooth/SDPBuffer.h:ReadElement (lines
   155 and 170: VLAs sized from a remote 32-bit length) and SDPBuffer.h:ReadString line 236
   (`ReadExactly(&str, ...)`). src/add-ons/kernel/bluetooth/btCoreData/ConnectionInterface.cpp:
   allocate_command_ident (fNextIdent never advanced), free_command_ident (void, double socket release in
   l2cap_signal.cpp:l2cap_handle_signaling_command and L2capEndpoint.cpp:_SendChannelConfig), and
   AddConnection (`goto update` re-adds a listed element).
   src/add-ons/kernel/network/protocols/bluetooth/l2cap/L2capEndpointManager.cpp:Disconnected (readers
   never woken, channels stay bound). src/add-ons/kernel/bluetooth/hci/bluetooth.cpp:UnregisterDriver
   (connections of a gone controller kept). h2generic panics on fragmented ACL.
6. **#582 bluetooth_server** (port). Evidence: src/servers/bluetooth/LocalDeviceImpl.cpp:
   LocalDeviceImpl::InquiryResult and InquiryResultWithRSSI (`count` from the event with no `elen` bound).
   LocalDeviceImpl.cpp:151 (link key read back as a pointer, so stored bonds never really worked).
   NULL ServerRemoteDevice in ConnectionComplete and DisconnectionComplete.
7. **#999 ACL atomicity and reset** (port, after #252). Evidence: src/add-ons/kernel/bluetooth/hci/
   bluetooth.cpp:PostACL line 340 (`// TODO: ATOMIC!`): data and signaling threads interleave
   fragments.
8. **#396 bluetooth_hid driver** (port, new capability; needs the HID host, see below).
9. **#1000 bond stores** (take staged, with tests; value only once wired).
10. **#1031 Intel BT firmware** (port, with drivers-a #178 only).

#### Landing order for "Bluetooth HID with stored bonds"

Merge order in Renku is 252, 315, 396, 481, 582, 1031, 901, 1057, 999, 1000. Hard dependencies:

1. **#178** (drivers-a, Intel loader): only for #1031, but #252's h2generic commits were written on top
   of it. Either take #178 first or resolve the h2generic context by hand.
2. **#252**: kernel L2CAP/HCI/h2generic fixes. Without them an HID device's two L2CAP channels (PSM 0x11
   and 0x13) fail: idents are reused, pending responses crash, and a CSR stall loses the
   encryption-time packets. It also adds headers/private/drivers/bluetooth_hid.h.
3. **#999**: needs #252's RemoveConnections and bool free_command_ident.
4. **#315 + #481**: the kit. SSP is required for keyboards, mice and gamepads to pair at all.
   #481 defines BT_MSG_GET_CONNECTED_DEVICES.
5. **#582**: the server. It needs #481. Its key persistence is the first working "stored bond" (link key
   saved on LINK_KEY_NOTIFY and handed back on LINK_KEY_REQ).
6. **#396**: the driver, with the bluetooth_hid.h from #252.
7. **#1000**: the stores, dormant.
8. **Missing in RenkuOS (needs Renga work, or a later Renku PR):** (a) the HID host in bluetooth_server
   that opens L2CAP PSM 0x11/0x13, fetches the HID descriptor through SDP, opens
   /dev/input/bluetooth_hid/control and feeds reports. It does not exist in renku/main at 25d5ad3271
   (SDPClient::_NotifyHIDProfile only traces). (b) the wiring of BondStore and KeyVault into
   LocalDeviceImpl, with reconnect of a bonded HID on startup.

Until (a) lands, #396 builds but nothing creates devices. M-9's target is therefore not deliverable from
Renku alone.


### 2d. MediaTek mwx(4) and openbsd_wlan


1. **PR 166, port two checks** (wlan_control IEEE80211_IOC_HAIKU_JOIN). Evidence: origin/ce/main
   src/libs/compat/openbsd_wlan/net80211/ieee80211_haiku.cpp:wlan_control lines ~370-382 does
   `calloc(1, ireq.i_len)` then reads `haiku_join->i_nwid_len` with no minimum length, and copies
   `i_key_len` bytes from `haiku_join->i_key` bounded only by sizeof(i_psk), not by i_len. Upstream has the
   same gap (as of b3e9aa6882; upstream cbe073b1d9 adds a privilege check but not the length check). Small,
   kernel-memory safety, group a.
2. **Upstream b1d497bb69 (= PR 471 af7c71aba8)**: scan-done notification. Evidence:
   ieee80211_haiku.cpp:ieee80211_notify_scan_done is `#if 0` on origin/ce/main and ieee80211_node.c:
   ieee80211_end_scan never notifies, so net_server's AutoconfigLooper never auto-joins on iwx/iwm/wpi.
   Take upstream's version (also take upstream 6d63416465 and cbe073b1d9 with it; Renga has none of the three).
3. **PR 174** keep RSN on same-SSID set. Evidence: ieee80211_haiku.cpp:wlan_control IEEE80211_IOC_SSID
   calls SIOCS80211NWID, whose OpenBSD handler calls ieee80211_disable_rsn(); nothing restores it.
4. **PR 176 + PR 471 a9d0b81e21** (ieee80211_input.c:ieee80211_recv_disassoc / ieee80211_recv_deauth have
   no BSSID check and no AUTH-state re-auth on origin/ce/main; file identical to upstream df7ad29b12).
5. **PR 175** deauth on leave (ieee80211_haiku.cpp:wlan_control IEEE80211_IOC_MLME only clears the NWID;
   `struct ieee80211req_mlme mlme;` is uninitialised when i_len is short).
6. **PR 471 9062ad2823** current BSS in scan results (ieee80211_haiku.cpp:wlan_control
   IEEE80211_IOC_SCAN_RESULTS walks SIOCG80211ALLNODES only).
7. **PR 173** watchdog (no caller of if_watchdog anywhere in origin/ce/main src/libs/compat). Highest
   behavioural change of the set: medium risk, needs Intel hardware test.
8. **mwx series as an option** (79+163+164+177+470+886+64, firmware per 165 adapted): only after the
   binding hook in section 3 exists. Medium/large, protected path, no QEMU coverage (no emulated Wi-Fi).

None of these can run in Renga's QEMU harness (no emulated 802.11 device); only a userland unit test of the
binding logic (section 3) can.

Suggested application order on Renga: upstream b1d497bb69, 6d63416465, cbe073b1d9; then 166 (port), 176,
a9d0b81e21, 175, 174, 9062ad2823, 173. Renku's base blob of ieee80211_haiku.cpp (18f003617e) differs from
Renga's (29db8bf25b) and upstream's newest (b3e9aa6882), so expect small context conflicts, not semantic ones.


### 2e. FreeBSD compat, iflib, net80211, other Wi-Fi and NIC drivers


1. **#499 m_free tags (upstream bb992ef3e1)**: every received Wi-Fi frame leaks an m_tag. `src/libs/compat/freebsd_network/mbuf.c:m_free` deletes tags only for `(M_PKTHDR|M_NOFREE)`. Renga's own mt7921e is hit as well: `linuxkpi_wlan/imported/linux_80211.c` calls `ieee80211_add_rx_params()` (line 8907) and `m_tag_alloc()` (line 9002) per frame. One line.
2. **#483 compat_send leak (upstream b96eb67dce)**: `device_hooks.c:compat_send` returns without freeing on a read failure or DEVICE_CLOSED.
3. **#128 scan pause and media pin**: `freebsd_wlan/net80211/ieee80211_scan_sw.c:cancel_scan` pauses requested scans. `ieee80211_ioctl.c:ieee80211_ioctl` (SIOCSIFMEDIA) lets wpa_supplicant pin iv_des_mode, which undercuts Renga's band preference on mt7921e.
4. **#130 taskqueue wakeup**: `freebsd_network/taskqueue.c:taskqueue_thread_enqueue` always uses B_DO_NOT_RESCHEDULE. net80211's ic_tq (`ieee80211.c:327`) uses it. Two lines plus a host test.
5. **#1062/#1063/#1064/#1065 iflib**: `freebsd_iflib/iflib.c:iflib_irq_free`, `iflib_free_intr_mem`/`iflib_device_deregister`, the msi fallback (line 6798) and `iflib_tqg_detach` are all unfixed. These are FreeBSD backports; each is 1-6 lines.
6. **#1074 atomic_readandclear_32**: `compat/machine/atomic.h:21` maps it to void `atomic_set()`. Take that line now, then the em 82574 PHY-hang recovery, then #1066.
7. **#199 da1cf19728 + #230 scan-result order**: `ieee80211_ioctl.c:ieee80211_ioctl_getscanresults` uses cache order, so wpa_supplicant's 24 KB buffer misses the target in crowded areas.
8. **#129 assoc-resp seqno and 802.11h IEs**: `ieee80211_sta.c:sta_input` (check_rxseq on a retried assoc response); `ieee80211_output.c:ieee80211_add_powercapability`/`ieee80211_add_supportedchannels`.
9. **123d72191d compat security**: take upstream 3fdb16b75c, cbe073b1d9 and 5adafe52cd. Then port the copyin/copyout kernel-range check (`compat/sys/systm.h` copyin/copyout = bare user_memcpy) and the kernel ifreq copy in `device_hooks.c:compat_control`.
10. **#482 compat_close/if_detach**: `device_hooks.c:compat_close` leaves wired NICs running; `if.c:if_detach` leaks multicast entries, if_addr and ifq_drv mbufs.
11. **#544 TRACE_WLAN off**: `freebsd_wlan/net80211/ieee80211_haiku.cpp:65`. Trivial.
12. **#62 bridge bus mastering**: `freebsd_network/pci.cpp:pci_enable_busmaster`. It also serves LinuxKPI `pci_set_master()`.
13. **#134 generic parts**: `if.c:if_free_inplace` (no receive_queue drain), `if.c` double IF_ADDR_LOCK_INIT (lines 183, 338), `ieee80211_output.c:ieee80211_vap_pkt_send_dest` (returns 0), the MLME-leave state-task drain.
14. **#400 cv alignment**: `compat/sys/condvar.h` (ARM only in practice, harmless on x86).
15. **#305 + #395 USB compat**: `usb.cpp:usbd_xfer_set_frame_data`, `usbd_transfer_submit`, `usbd_xfer_set_stall`, plus `busses/usb/ehci.cpp:EHCI::FillQueueWithData` (NULL descriptor). These help run(4) (ralinkwifi) and the other USB Wi-Fi drivers.
16. **#474 87bd605eac**: `src/preferences/network/InterfaceView.cpp:_Update` leaks removed items and skips the next one.
17. **#505 f866000c80 rtwn RSSI**: `realtekwifi/dev/rtwn/if_rtwn_rx.c:rtwn_rx_common`.
18. **#199 43aaca4076 zeroed BSSID**: `ieee80211_haiku.cpp:start_wlan`.
19. **#199 21a0ea25d0 EWOULDBLOCK**: `condvar.cpp:cv_timedwait`. Check `lkpi_sema.c:_sema_timedwait` and lkpi_errno_from_haiku first.
20. **#584 compat part (upstream 6d63416465)**, then the UI scan-request into Renga's NetworkStatus.
21. **#597 openbsd_wlan roaming** (iwm/iwx behaviour change).
22. **#463/#464 hyperv_netvsc** (new; MIT; with the VMBus fixes).
23. **#200 + fixes + #607/#722 athp (QCA6174)**: new, large (62k lines), experimental. Needs #199's bus/atomic compat parts.
24. **#136 + #134 hooks broadcom43xxn (BCM43224)**: new, large. Apache-2.0 vpaes needs a licence decision.
25. **RTL8723BS series (#277, #500-#505, #782, #497)**: blocked on the SDIO mmc/sdhci work from another slice.


## 3. mwx(4) as an option beside LinuxKPI mt7921e: binding and selection


**Who claims what.**

| PCI ID | mt7921e (Renga, LinuxKPI; imported/mt76/mt7921/pci.c mt7921_pci_device_table, manifest data/system/data/linuxkpi/drivers/mt7921e) | mediatekwifi (Renku mwx; if_mwx.c mwx_devices[] under __HAIKU__) |
| --- | --- | --- |
| 14c3:7961 MT7921 | yes | yes |
| 14c3:7920 MT7920 | yes | yes |
| 14c3:7922 MT7922 | yes | yes (PR 470, tested by Renku on real hardware) |
| 14c3:0616 RZ616 (MT7922) | yes | yes (PR 886, tested by Renku) |
| 14c3:0608 MT7921K | yes | no (under `#ifndef __HAIKU__`) |
| 0b48:7922 ITTIM MT7922 | yes | no |
| MT7925 / RZ717 | no | no (unclaimed on Haiku) |

Every ID mwx claims is also claimed by mt7921e.

**How a device gets bound today.** Both are legacy network drivers published under dev/net (mt7921e is in
build/jam/images/definitions/minimum for x86_64). When /dev/net is scanned, devfs loads each driver and calls
init_hardware. Both go through the same freebsd_network code: mwx through HAIKU_FBSD_WLAN_DRIVER_GLUE, and
mt7921e through LinuxKPI's bridge driver `lkpi, pci` (lkpi_pci.c, whose probe matches the
MODULE_DEVICE_TABLE linker set). That code is src/libs/compat/freebsd_network/driver.c:
_fbsd_init_hardware_pci. It probes every PCI device, then calls `gPci->reserve_device(bus, dev, fn,
gDriverName)`. The first driver to reserve the device keeps it. The other logs "Failed to reserve" and
skips it.

If both drivers are installed, they never attach to the same device at once. Which one wins, though,
depends on devfs's load order in the dev/net directory, which nothing defines. So Renku PR 302, which adds
mediatekwifi to the image, would make the choice between mwx and mt7921e random. Renga's
driver_override.h (driver_system_copy_path) only chooses between copies of the same-named driver. It
cannot choose between two different drivers. LinuxKPI Manager's SetEnabledAtBoot toggles the dev/
link, but only for non-packaged drivers.

**What is needed** (one driver binds a device at a time; mt7921e stays the default):

1. **One kernel-side policy, in shared code.** Add a check in freebsd_network driver.c:_fbsd_init_hardware_pci,
   before reserve_device(): `compat_binding_allows(gDriverName, vendor, device, bus, dev, fn)`. Both drivers
   reach that code, so a single hook covers both. Put the policy in a header-only helper, testable in
   userland like driver_override.h. The helper reads a driver_settings file, e.g.
   `~/config/settings/kernel/drivers/device_bindings`:
   `device 14c3:7922 { driver mediatekwifi }`, optionally keyed by PCI location for machines with two cards.
   Rules:
   - With no entry, a driver marked "alternative" in its glue claims nothing.
     For example, add `HAIKU_DRIVER_ALTERNATIVE(mt7921e)` to the mediatekwifi glue.
   - So installing mwx changes nothing until the user selects it (rule 3).
   - With an entry, only the named driver may reserve the device. The default (mt7921e) steps aside only
     if the named driver's binary exists, so a removed package cannot leave the card unbound.
   - LinuxKPI's lkpi_sysinit.c already reads driver_settings, so the same file format fits.
2. **GUI switch.** The natural home is LinuxKPI Manager:
   - It already lists devices from per-driver manifests with vendor/device lines and writes settings files.
   - Add a manifest for mediatekwifi (class network, `alternative_to mt7921e`, the four device lines).
   - Add a "Driver for this device" popup that writes device_bindings.
   - Network preferences can show the bound driver read-only, with a link to the Manager.
3. **Switching.** The first version should say "applies after restart". A live switch needs the following steps:
   - Take the interface down and remove it in net_server.
   - Close /dev/net/<old>/0 so devfs unloads the old driver, which unreserves the device in uninit_probed_devices().
   - Rescan /dev/net so the new driver's init_hardware runs.
   - Renga's 975c0effc4 (Wi-Fi drivers survive unload/reload) is the basis for this, but it is untested across two drivers.
4. **Firmware.** mwx loads `mwx-mt7961_*` and `mwx-mt7922_*` from firmware/mediatekwifi.
   - These are the same MediaTek blobs, renamed by OpenBSD, that Renga ships in a newer version (20261109)
     as Linux-named files for mt7921e.
   - Prefer a HAIKU_FIRMWARE_NAME_MAP in the mwx glue, pointing at mt7921e's files, over a second download.
     This is untested: mwx was tested by Renku only with the 20260224 builds from OpenBSD's 20260309p0
     archive. If the newer blobs misbehave, ship Renku's pinned archive inside the optional package.
   - Do not make the `haiku` package require mediatek_wifi_firmwares, as PR 165 does.
5. **Packaging.** Ship mediatekwifi (driver + manifest + firmware or name map) as an optional package, not
   in the regular image's driver list (drop PR 302).
6. **Tests.**
   - A userland test of the binding helper, like 3rdparty/ce/tests/linuxkpi/driver_override_test.cpp, runs in the QEMU harness.
   - The drivers themselves need a hardware checklist on MT7921, MT7922 and RZ616.

**Capability comparison** (why mt7921e stays the default):

| | mt7921e (LinuxKPI) | mwx |
| --- | --- | --- |
| Rates | HT/VHT/HE | HT20 receive only (PR 177); transmit at legacy/HT |
| A-MPDU | RX reordering with counters (148b321e9d) | — |
| Crypto | hw crypto with software fallback and rekey (86691f506b, c0405797ac) | group frames decrypted in software (PR 470) |
| Band | band preference (62a6c74185, 32c6ef1b6f) | — |
| Scan while associated | works | fails with "Device busy" (bgscan disabled) |
| Diagnostics | wifi-stats | — |

mwx's value is a small, ISC, non-LinuxKPI fallback when the LinuxKPI stack misbehaves on a machine. It is
also an independent second implementation for debugging.


## 4. Notes

### Decisions for the architect

1. **Bluetooth HID with stored bonds is not finished in RenkuOS.**
   - renku/main has no HID host in bluetooth_server. Nothing opens L2CAP PSM 0x11/0x13 or feeds `/dev/input/bluetooth_hid/control`.
   - #1000's BondStore and KeyVault are linked only into the test library.
   - Renga must write the HID host and the store wiring itself, or wait for Renku.
   - Also decide whether bluetooth_hid joins Renga's gamepad evdev bridge (F-42). Without it, Bluetooth pads do not reach SDL or Renguin.
   - Landing order: #178 (drivers-a) → #252 → #999 → #315 + #481 → #582 → #396 → #1000.
2. **mwx needs a new binding hook before it can ship.**
   - The mechanism is a device_bindings policy in `freebsd_network/driver.c:_fbsd_init_hardware_pci` (section 3), plus a LinuxKPI Manager switch.
   - Drop #302: putting mwx in the image as-is would make the choice between mwx and mt7921e random.
   - Do not let `haiku` require the mwx firmware (#165).
3. **Socket copy constructors (#1215, #1212).** Either port Renku's fixes, which keep the ABI, or take upstream 6e8d1d0fc8, which removes public copy constructors from `headers/os/net`.
4. **#880 sets TLS 1.2 as the minimum for all BSecureSocket users.** Keep `TLS_client_method()`.
5. **#888/#889 connection-policy module.** Skipped: there is no decider in the tree, and it conflicts with Renga's TCP keepalive, abortive close and TCP_INFO in `TCPEndpoint`. It could later become an optional firewall.
6. **Licences.**
   - broadcom43xxn's `renku_vpaes.S` is Apache-2.0: allow it, or build without it.
   - New binary firmware packages: QCA6174 (athp), rtw88 8723b, bcm43xx and Intel ibt (#1031). All are redistributable but not open source.
7. **#597 openbsd_wlan roaming hysteresis.** It changes iwm/iwx behaviour. Decide whether it needs a switch.

### Conflicts with Renga's own work

- **AF_UNIX.**
  - 14cf2510d5's UnixBufferQueue clamp must be merged into Renga's UnixStreamEndpoint/UnixFifo and respect the EMSGSIZE rule (a220f5823b).
  - The SO_SNDBUF/SO_RCVBUF 2 MiB clamp still passes Renga's QUIC test (1 MiB / 1.25 MiB).
  - Upstream 2747f7bbb2 and aa07448701 (unix MSG_CTRUNC/ancillary) overlap Renga's 2f6a1eb766, fcac2cd7b9 and 20ddccc472. Reconcile them before any upstream AF_UNIX sync.
- **TCP.** #889 does not apply to Renga's TCPEndpoint (keepalive 9c6d91571f, abortive close efd6464abe, TCP_INFO dcb5350b59). Upstream c82b8b8b94 (getsockopt writes the length back) helps Renga's TCP_INFO callers.
- **IPv6 hop limit.** #947's hop-limit hunk duplicates Renga's 836867b51a; drop it.
- **ioctl permissions.** e7c1c7e662's blanket "IOC_IN means root" rule could break Renguin, lkpictl and NetworkStatus running as non-root. Use upstream's explicit checks.
- **LinuxKPI Wi-Fi coupling.** Renga's mt7921e runs on freebsd_network and freebsd_wlan/net80211.
  - So #499, #128, #129, #130, #199, #230, #62 and #134 change mt7921e behaviour too.
  - Test them on the MT7922 together with Renga's band preference (62a6c74185, 32c6ef1b6f).
  - Before porting cv_timedwait returning EWOULDBLOCK (21a0ea25d0), check `lkpi_sema.c` and `lkpi_errno_from_haiku`.
  - Not yet checked: whether `lkpi_wlan_haiku.c`'s scan records pass #1270's new validation.
- **Auto-join series.** #472, #685 and #781 must merge around Renga's band-preference code in NetServer.cpp.
- **Renga's freebsd_network commits.** Port around them, do not replace them: 4bd97ba0e3, 16c9fa5db0, 1b143de253, c9134779d5 and 975c0effc4.
- **hid_shared.** It carries Renga's own work (F-42, KDL keyboard, MousePoller). Hand-port #252's 823649eb6e, and match the #396 Jamfile to Renga's hid_shared sources.
- **Network preferences.** #474: Renga's 936b689289 is richer (have). Only port the in-place menu update fix (87bd605eac) onto Renga's grouped entries.

### Uncertain

- **Fragment race.** In our reading, upstream 80efdad9de still reads a freed packet in StaleTimer, and Renku's DeleteRemoved avoids it. Not verified at run time.
- **Upstream 219c329333** inverts `IsValid()` in `BNetBuffer::AppendMessage`. Fix it if Renga syncs upstream libnetapi.
- **FreeBSD hashes.** The FreeBSD commit hashes cited by #1062-#1066/#1074 were not checked offline.
- **#173 openbsd_wlan watchdog** turns on iwx/iwm TX-timeout recovery for the first time. Renku tested the openbsd_wlan fixes only on MT7922, so each needs an Intel hardware run.
- **Testing.**
  - QEMU emulates neither Wi-Fi nor Bluetooth.
  - Harness-runnable today, with a small `CE-TEST` wrapper:
    - Renku's libnetapi SimpleTests.
    - The net_ioctl_permissions_test.
    - #1000's cppunit tests.
    - Host-side `*_test.py` fixtures for net80211, taskqueue and broadcom43xxn.
  - Could be written:
    - A bluetooth_hid control-node injection test.
    - A userland test of the mwx binding helper.
  - HttpProtocolTest needs Python in the image.
- **Out of slice but needed.** From drivers-a: #178 (Intel h2generic loader), #314 and #529. Also Renku's SDIO mmc/sdhci work (for RTL8723BS), the VMBus fixes a548aa5077 and 70638bf6c6 (for netvsc), and ef07db60b3 (for #1066). The graphics and input parts of 123d72191d belong to those areas.

### Detailed notes by sub-area

Detailed notes for each sub-area.

#### network stack, net_server, launch_daemon (22 units)


- **Upstream is not Renku.** Upstream's fixes (Dec 2026) often came from the same reporters (janos-szenfner,
  wainohito, jmgasper, "via RenkuOS"), but the code differs, so the scan's `upstream=0` is misleading. Take the
  upstream commits first, then port only Renku's remainders; the reverse order conflicts. Renga has none of
  the 36 upstream network commits since its base, including 2747f7bbb2 and aa07448701 (unix
  MSG_CTRUNC/ancillary), which overlap Renga's own AF_UNIX work. Those two belong to another scan, but they
  must be reconciled with Renga's 2f6a1eb766 / fcac2cd7b9 / 20ddccc472 before any upstream AF_UNIX sync.
- **Fragment race.** In my reading, upstream 80efdad9de leaves a use-after-free read: a StaleTimer hook that
  waits on sFragmentLock calls `sFragmentHash.Remove(packet)` after reassemble_fragments deleted the packet,
  and Remove hashes `packet->fKey`. Renku's DeleteRemoved avoids it. This was not verified at run time.
- **Socket buffer clamp vs Renga.** Renga's QUIC work keeps SO_RCVBUF/SO_SNDBUF of 1 MiB and more (its udp test
  checks `rcv >= 1048576`, `snd >= 1310720`). A 2 MiB maximum passes. Check any Renguin or Chromium caller
  that asks for more (Linux caps it silently, so a clamp is compatible).
- **getsockopt length.** Renga's `_user_getsockopt` never writes the length back. TCP_INFO callers (dcb5350b59)
  and Renguin programs that read `optlen` get the input size back. c82b8b8b94 fixes that; also check Renguin's
  own getsockopt path.
- **e7c1c7e662 blanket rule.** `(op & 0xe0000000) == 0x80000000` makes every BSD `_IOW` socket ioctl root-only.
  Renga runs Renguin programs, lkpictl and NetworkStatus; any of them run as non-root and using an `_IOW`
  request would break. Prefer upstream's explicit checks.
- **#889 / #888.** The policy hooks change the net_socket_module_info ABI (get_owner appended) and the TCP SYN
  path. They conflict textually and semantically with Renga's keepalive, abortive close and TCP_INFO in
  TCPEndpoint. No decider exists in-tree, so there is no user value today. If wanted later, ship it as an
  option (module present, inactive without a decider) with a GUI firewall; that is the architect's call.
- **#947.** The hop-limit hunk duplicates Renga's own fix (836867b51a, `buffer->hop_limit`); drop it. The
  net_buffer clone change (stored header) is still worth checking for raw-socket users, though Renga's
  hop-limit path no longer needs it. #1130 in Renku depends on #947's resolver-source fields; port #1130
  independently first.
- **Auto-join series (#472, #685, #781, #976).** These interact with Renga's band-preference steering
  (32c6ef1b6f: 30 s pin, 60 s back-off in net80211). Renku's 60 s to 5 min auto-join back-off sits in
  net_server; the two timers are independent, but they should be tested together on hardware.
  #976 requires a wpa_supplicant (HaikuPorts) change; without it the new message is never received, which is
  harmless but dead code.
- **950 HTTP half.** Renga `src/kits/network/libnetservices/HttpRequest.cpp` equals the pre-image, so the
  chunk-size overflow (strtol, chunkSize + 2) is present. Judge it together with #879 in the kits slice.
- **Licences.** All files are MIT, except getaddrinfo.c (NetBSD/KAME BSD, fine). The ports from airos-works,
  r5os and haiku-graviton state MIT.

#### Network Kit (libnetapi, libnetservices, libnetservices2, TLS, cookies)


- **Upstream regression to avoid.** Upstream 219c329333 (BNetBuffer AppendMessage) has `if (flattenedData.IsValid()) return B_NO_MEMORY;`, which inverts the check, so AppendMessage always fails. If Renga syncs upstream libnetapi, add the `!` (and report it upstream). Renku's #1210 has the correct logic.
- **Copy constructors: architect decision.** Upstream 6e8d1d0fc8 makes BAbstractSocket, BSocket, BDatagramSocket, BSecureSocket and BProxySecureSocket non-copyable. It removes public copy constructors and their definitions from libbnetapi, which breaks the ABI for any binary that used them (rare, but a headers/os/net change). Renku's #1215/#1212 fix the copies instead and keep the ABI.
  - Recommendation: port Renku's fixes now (no ABI change).
  - Alternatively, take upstream's version at the next sync, which also needs the BStreamMessenger refactor (#1219), because BSocketMessenger relied on the copy constructors.
- **#880 policy change.** `SSL_CTX_set_min_proto_version(TLS1_2_VERSION)` drops TLS 1.0/1.1 for every BSecureSocket user (WebPositive, HaikuDepot, pkgman via libnetservices).
  - It is correct practice, but it is a behaviour change; it is architect-visible but low-risk.
  - Renku's follow-up ea0d5acf6e changes `TLS_client_method()` to `TLS_method()` with no stated reason. Keep the client method.
  - In `_SetupCommon`, Renku's code conflicts textually with upstream 19d0ba99d5 (BIO_set_nbio, brace style) and 7b4598838a (Private rebuild). Merge by hand, and take upstream 7b4598838a rather than Renku's #1024 for the BIO lifetime.
- **#879 strictness.** It rejects `Transfer-Encoding` values other than a single `chunked`, so `gzip, chunked` becomes a ProtocolError. This is RFC-correct for a client that cannot decode the other codings, but some servers send it. libnetservices2 is used by HaikuDepot. Run HttpProtocolTest (needs testserver.py, so Python in the test image) before landing.
- **#1174 and the package guard.** The change is in `src/kits/package/FetchFileJob.cpp` (download retry loop only). Renga's copy is identical to origin/master, so it applies cleanly. Confirm with the package-guard owner that the 60 s inactivity timeout and resume do not interact with guard checks on partially downloaded files. Truncation on failure is kept for non-stall errors.
- **#1219.** Neither Renga nor upstream has an in-tree user of BSocketMessenger/BStreamMessenger. Upstream's BStreamMessenger allocates a peer-supplied uint32 size unbounded (up to 4 GiB). If Renga ever uses it, add Renku's 64 MiB bound. Worth reporting upstream.
- **#1270 and Renga's Wi-Fi work.** Renga changed `ieee80211_ioctl.c` (32c6ef1b6f, 62a6c74185 band preference), but not `getstainfo_common`, so the one-line fix applies.
  - `NetworkDevice.cpp` is unchanged in Renga. Renga's Wi-Fi UI work (NetworkStatus, F-34) consumes its output, so `B_BAD_DATA` on malformed records now surfaces as a failed scan instead of garbage. This is acceptable.
  - Not checked: whether the LinuxKPI 802.11 ioctl path (lkpi_wlan_haiku.c) produces records that pass `is_valid_scan_result` (isr_ie_off must be at least sizeof(result), and the SSID is at isr_ie_off). Verify with mt7921e scan before landing.
- **Jamfile conflicts.** Renku's `src/tests/kits/net/Jamfile` changes are stacked, so cherry-picks of #1208 and #1207 fail on the Jamfile only. Merge the SimpleTest lines by hand.
- **Harness.** The SimpleTest binaries print their own pass/fail. Adding them to Renga's QEMU harness needs a small `3rdparty/ce/tests/network` wrapper that emits `CE-TEST` lines. All are offline except HttpProtocolTest.

#### Bluetooth units (network slice)


- **hid_shared conflict (protected, Renga's own work):** 823649eb6e (in #252) and the #396 Jamfile touch
  hid_shared. Renga's JoystickProtocolHandler has fGamepadBridge and DeviceRemoved() (F-42), so port the
  fLastUpdateThread wait by hand. headers/private/device/joystick_driver.h calloc is a clean one-liner.
  Renga's MouseProtocolHandler uses MousePoller and `Device()->IsRemoved()`. The BT HIDDevice provides
  IsRemoved(), but polling behaviour with a push-fed device needs a test. Decide whether bluetooth_hid
  joins the gamepad evdev bridge (-DHID_GAMEPAD_EVDEV plus GamepadEvdevBridge.cpp, GamepadIdentity.cpp,
  HidrawProtocolHandler.cpp, the gnu compat headers). Without it, BT gamepads reach only BJoystick and
  not SDL or Renguin evdev.
- **Upstream overlap:** haiku-upstream b7a879960e changes L2capEndpoint::Free() and l2cap.cpp to a void
  free hook. Only the context collides with #252's l2cap hunks. Whichever lands second needs a rebase;
  no semantic conflict.
- **Renku base drift:** Renku lacks origin/master 9caa3a414a ("bluetooth: Fix inverted comparison") in
  SDPClient.cpp, and upstream's server icon rdef change came later. #582 may hit context conflicts
  there; keep Renga's/upstream's lines.
- **#999 dormant parts:** encrypted, authenticated, securityFailed, authenticatingUntil and
  securityRequests are written by PostEvent and read by nothing in renku/main. aclRoom is set to -1 only.
  bluetooth_device (headers/os/bluetooth/HCI/btHCI_transport.h, kernel-only block) grows by one field,
  so the bt module and all BT drivers must be rebuilt together (they are, in one image).
- **Testing:** QEMU has no usable Bluetooth controller emulation (usb-bt-dongle was removed), so Renga's
  harness cannot exercise #252, #999, #481 or #582 end to end. Feasible additions: a CE-TEST for
  SDPBuffer bounds (userland, header-only class); a bluetooth_hid control-node injection test (#396);
  and running #1000's cppunit tests via UnitTester. Everything else needs real hardware. Renku tested on
  a Toshiba AC100 (CSR, ARM) and an Xbox controller.
- **Licence:** all source is MIT (Haiku or A. Bernardi; some commits "Assisted-by: Claude"). #1031
  firmware is Intel's redistributable firmware licence, shipped with the package.
- **Out of slice but needed:** #178 (Intel h2generic loader), #314 (l2cap listening socket readable) and
  #529 (hid report fixes, MouseReportDecoder) are in slice-drivers-a. 203ddc8de9 (#143) touches the
  bluetooth add-on and is judged in the network-stack rows (#143).

#### FreeBSD compat, iflib, net80211, other Wi-Fi and NIC drivers (network slice)


- **LinuxKPI coupling.** Renga's LinuxKPI Wi-Fi (linux_80211.c) runs on freebsd_network and freebsd_wlan/net80211. Every net80211 and freebsd_network change above therefore also changes mt7921e behaviour: #499, #128, #129, #130, #199, #230, #62 and #134's MLME drain. Run them through Renga's linuxkpi and wifi tests and on the maintainer's MT7922 before merging. #128's media fix and Renga's band preference (setmlme_assoc_sta, IEEE80211_IOC_HAIKU_BAND_PREFERENCE) should be tested together.
- **cv_timedwait returning EWOULDBLOCK** changes a code that LinuxKPI's sema translates. Haiku's EWOULDBLOCK is B_WOULD_BLOCK (negative). Confirm that lkpi_errno_from_haiku maps it to FreeBSD EWOULDBLOCK, so _sema_timedwait keeps working.
- **Renga's own freebsd_network work is kept.** Port around mtx_owned (4bd97ba0e3), the compat_control private hook (16c9fa5db0), atomic_set_* as OR (1b143de253), taskqueue_enqueue_flags (c9134779d5) and the if_detach/if_free_inplace lock handling (975c0effc4). #134's if.c hunk removes IF_ADDR_LOCK_DESTROY from if_detach, which Renga already did; take only the IF_ADDR_LOCK_INIT removal and the IF_DRAIN.
- **#1066's em(4) hunk context** uses Renku's ef07db60b3 (igb media through an iflib reset; EM_LINK_STATE_*_RESET_PENDING). That unit is not in this slice (probably drivers-a). Port without it, or take ef07db60b3 first.
- **#1062-#1065/#1074/#1066** cite FreeBSD commit hashes that were not verified offline. If they are real, prefer a direct FreeBSD cherry-pick.
- **123d72191d** is a security advisory. Its graphics part (intel_extreme, radeon_hd shared areas) and input part (goodix_touch, rmi4) belong to the graphics and input areas. Its brcmfmac hunk follows #159, which is skipped. The copyin range check can break any path that hands net80211 a kernel i_data pointer. Renku adds openbsd copy macros for that reason, and Renga's Haiku-private ioctls (HAIKU_JOIN, BAND_PREFERENCE) and LinuxKPI paths should be audited before it lands.
- **Licences.** broadcom43xxn has one Apache-2.0 file (renku_vpaes.S, from OpenSSL). Apache-2.0 is outside the MIT/BSD/ISC rule, so the architect must decide. The firmware packages (athp QCA6174, rtw88 8723b, bcm43xx) are redistributable binary-only licences and need licence files in data/licenses, as Renku does. Use the RTL8723B rtw88 files under their BSD-3-Clause option.
- **Build plumbing.** Renku's build plumbing references `build/jam/repositories/Renku`. Map it to Renga's repository files (RengaPorts) and Renga's firmware layout.
- **Option, not replacement.** None of these new drivers duplicates a Renga driver, so rule 3 does not apply today. If Renga later ports Linux ath10k or brcmsmac through LinuxKPI, athp and broadcom43xxn become the alternatives, behind the same one-driver-binds switch the mwx/mt7921e question needs.

#### mwx / openbsd_wlan


- The openbsd_wlan fixes (166, 173-176, 471) are independent of mwx. In Renga they affect iaxwifi200
  (iwx), idualwifi7260 (iwm) and iprowifi3945 (wpi), the OBSD_WLAN users in origin/ce/main. Renku tested
  them on MT7922 under mwx only, and compiled them only for the Intel drivers. Each needs one Intel
  hardware run (join, leave/rejoin, wrong-password retry, AP reboot) before batch 19 ships.
- PR 173 starts iwx/iwm's TX-timeout watchdog for the first time on Haiku. A spurious reset is possible.
  It is the riskiest of the small fixes.
- PR 471 af7c71aba8 and upstream b1d497bb69 differ:
  - Renku notifies on every scan pass, including background scans.
  - Upstream notifies only when !bgscan.
  - Take upstream's. If auto-join needs bgscan notifications, add that later.
- Renku's mwx group-address fix sets keys for software crypto via ieee80211_set_key(). That is mwx-local
  and does not touch Renga's LinuxKPI crypto path.
- The mwx commit 0e5a40c74c says "Ported-from: Linux v6.18 mt76 ... Ported-from-license: ISC". Recent
  mt76 files are SPDX BSD-3-Clause-Clear (Renga's mt7921e manifest says so). Both licences are
  permissive. Record the right one when importing.
- The firmware is MediaTek's redistributable binary licence, not OSI. Renga already ships the same
  vendor's blobs for mt7921e, so this adds no new licence class.
- PR 165 changes build/jam/FileRules (protected): it adds a SHA-256 argument to DownloadFile. That change
  is useful on its own and independent of mwx.
- No unit here touches Renga's LinuxKPI, linuxkpi_wlan or mt7921e code. There is no conflict with rule 2
  as long as mwx stays opt-in.
