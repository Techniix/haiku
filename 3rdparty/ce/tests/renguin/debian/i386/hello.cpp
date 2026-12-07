/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 *
 * Renguin test (batch 18, roadmap R14): a dynamically linked i386 C++
 * program in the multiarch Debian root, against its i386 glibc and
 * libstdc++ (libc6:i386, libstdc++6:i386 beside the amd64 ones), as a
 * 32-bit game's own code is. One line per check ("<name> ok" or
 * "<name> FAIL: ..."), then "ok".
 *
 *  ilp32       a 32-bit program: 4-byte pointers and longs, its own
 *              address and the stack below 4 GiB
 *  platform    AT_PLATFORM "i686" from the i386 auxiliary vector
 *  exceptions  a std::runtime_error thrown 20 frames down and caught
 *              (libgcc_s's i386 unwinder, .eh_frame_hdr through
 *              dl_iterate_phdr)
 *  threads     four std::threads with a mutex and a condition variable
 *              (futexes and TLS through %gs)
 */
#include <sys/auxv.h>

#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

static int sFailures = 0;

static void
check(const char* name, bool pass, const std::string& detail)
{
	if (pass)
		std::cout << name << " ok\n";
	else {
		std::cout << name << " FAIL: " << detail << "\n";
		sFailures++;
	}
}

[[gnu::noinline]] static int
deep(int level)
{
	if (level == 0)
		throw std::runtime_error("from deep");
	std::string keep = "frame " + std::to_string(level);
	return deep(level - 1) + (int)keep.size();
}

int
main()
{
	int local = 0;
	uint64_t code = (uint64_t)(uintptr_t)(void*)&main;
	uint64_t stack = (uint64_t)(uintptr_t)&local;
	check("ilp32", sizeof(void*) == 4 && sizeof(long) == 4
			&& code < (1ULL << 32) && stack < (1ULL << 32),
		"pointer " + std::to_string(sizeof(void*)) + " long "
			+ std::to_string(sizeof(long)));

	const char* platform = (const char*)getauxval(AT_PLATFORM);
	check("platform", platform != NULL && strcmp(platform, "i686") == 0,
		std::string("AT_PLATFORM ") + (platform != NULL ? platform : "none"));

	std::string caught;
	try {
		deep(20);
	} catch (const std::exception& exception) {
		caught = exception.what();
	}
	check("exceptions", caught == "from deep", "caught [" + caught + "]");

	std::mutex lock;
	std::condition_variable changed;
	int ready = 0;
	long total = 0;
	std::vector<std::thread> threads;
	for (int i = 0; i < 4; i++) {
		threads.emplace_back([&, i] {
			long sum = 0;
			for (int j = 0; j <= 1000; j++)
				sum += j * (i + 1);
			std::unique_lock<std::mutex> guard(lock);
			total += sum;
			ready++;
			changed.notify_all();
		});
	}
	{
		std::unique_lock<std::mutex> guard(lock);
		changed.wait(guard, [&] { return ready == 4; });
	}
	for (auto& thread : threads)
		thread.join();
	// 500500 * (1 + 2 + 3 + 4)
	check("threads", total == 5005000, "total " + std::to_string(total));

	if (sFailures == 0)
		std::cout << "ok\n";
	return sFailures == 0 ? 0 : 1;
}
