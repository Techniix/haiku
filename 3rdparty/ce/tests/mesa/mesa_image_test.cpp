/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	Mesa option A (decisions log, 2026-11-27, batch 15): the image itself
	ships libglvnd and mesa 26.3 (no pkgman transaction, no network): since
	the package marker (M-4) libglvnd 1.7.0-101 and mesa 26.3.0-102, which
	provide renga_package. Runs in every run of a renga-* image (second phase, with the
	desktop): the active packages are those versions, with gcc_syslibs 15,
	llvm21_libs and the Vulkan loader, and no mesa 22 leftovers
	(mesa_swpipe, llvm12_libs); then mesa_upgrade_test's OpenGL checks: a
	BGLView in fresh processes with no Vulkan ICD and with lavapipe only
	(llvmpipe, OpenGL 4.x, GLSL 4.x, the read-back pixels), GLInfo running
	5 s, GLTeapot running 10 s and drawing. In QEMU the renderer is
	llvmpipe.

	Output format: see 3rdparty/ce/README.md.
*/

#define SUITE "mesa_image"
#define MESA_IMAGE_TEST 1

static int image_main(const char* program);

// the transaction's and the second boot's helpers are not used here
#pragma GCC diagnostic ignored "-Wunused-function"
#include "mesa_upgrade_test.cpp"
#pragma GCC diagnostic warning "-Wunused-function"


struct ImagePackage {
	const char* name;
	const char* version;
		// the exact version, or a prefix ending in "."
};

static const ImagePackage kImagePackages[] = {
	{ "libglvnd", "1.7.0-101" },
	{ "libglvnd_devel", "1.7.0-101" },
	{ "mesa", "26.3.0-102" },
	{ "mesa_devel", "26.3.0-102" },
	{ "mesa_eglvnd", "26.3.0-102" },
	{ "mesa_lavapipe", "26.3.0-102" },
	{ "gcc_syslibs", "15." },
	{ "llvm21_libs", "21." },
	{ "vulkan_loader", "1.4." },
};

// mesa 22.0.5's own packages, which the image no longer carries
static const char* kGone[] = { "mesa_swpipe", "llvm12_libs" };


static void
check_image_packages()
{
	std::map<std::string, std::string> packages = active_packages();
	std::string found;
	std::string wrong;
	for (const ImagePackage& expected : kImagePackages) {
		std::map<std::string, std::string>::iterator it
			= packages.find(expected.name);
		std::string version = it == packages.end() ? "none" : it->second;
		found += std::string(expected.name) + "-" + version + " ";
		size_t length = strlen(expected.version);
		bool prefix = length > 0 && expected.version[length - 1] == '.';
		if (prefix ? version.compare(0, length, expected.version) != 0
				: version != expected.version)
			wrong += std::string(expected.name) + " ";
	}
	report("versions", wrong.empty(), "%s%s", trimmed(found).c_str(),
		wrong.empty() ? "" : (" (wrong: " + trimmed(wrong) + ")").c_str());

	std::string left;
	for (const char* name : kGone) {
		std::map<std::string, std::string>::iterator it = packages.find(name);
		if (it != packages.end())
			left += std::string(name) + "-" + it->second + " ";
	}
	report("mesa22_gone", left.empty(), "%s", left.empty()
		? "no mesa_swpipe, no llvm12_libs"
		: ("still active: " + trimmed(left)).c_str());
}


static int
image_main(const char* program)
{
	// for BScreen (the GLTeapot capture); the children exec at once
	BApplication app("application/x-vnd.Renga-mesa-image-check");
	printf("CE-SUITE %s START\n", SUITE);
	fflush(stdout);
	bigtime_t start = system_time();
	bigtime_t last = start;
	while (system_time() - start < 120000000LL && !deskbar_running()) {
		heartbeat("waiting for the desktop session", start, last);
		snooze(1000000);
	}
	printf("CE-INFO mesa_image_test: desktop session %s after %.0f s\n",
		deskbar_running() ? "up" : "not up", (system_time() - start) / 1e6);

	check_image_packages();
	gl_checks(program);

	printf("CE-SUITE %s DONE failures=%d\n", SUITE, sFailures);
	return sFailures == 0 ? 0 : 1;
}
