/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	RenkuOS #1000's bluetooth_server stores (BondStore, KeyVault,
	DeviceCache, SettingsFile; relay M-22 b), with Renku's own cppunit tests
	(src/tests/servers/bluetooth: BondStoreTest, DeviceCacheTest) linked in
	unchanged. The stores are dormant: bluetooth_server does not use them
	yet. This runner takes the "BluetoothServer" suite from cppunit's
	registry, as UnitTester would, and prints one CE-TEST line per test
	case:

	  bluetooth_stores.<Fixture>::<Test>   the case ran without a failure
	  bluetooth_stores.count               at least the 24 cases Renku's
	                                       tests had when they were taken
*/


#include <cppunit/Exception.h>
#include <cppunit/Test.h>
#include <cppunit/TestFailure.h>
#include <cppunit/TestListener.h>
#include <cppunit/TestResult.h>
#include <cppunit/extensions/TestFactoryRegistry.h>

#include <stdio.h>
#include <string>


#define SUITE "bluetooth_stores"


// what BluetoothServerTestAddon.cpp gives UnitTester
extern "C" const char*
getTestSuiteName()
{
	return "BluetoothServer";
}


class Listener : public CppUnit::TestListener {
public:
	Listener() : fFailed(false), fCases(0), fFailures(0) {}

	virtual void startTest(CppUnit::Test* test)
	{
		fFailed = false;
		fMessage.clear();
	}

	virtual void addFailure(const CppUnit::TestFailure& failure)
	{
		fFailed = true;
		CppUnit::Exception* exception = failure.thrownException();
		if (exception != NULL) {
			fMessage = exception->what();
			char line[64];
			snprintf(line, sizeof(line), " (line %d)",
				exception->sourceLine().lineNumber());
			fMessage += line;
		} else
			fMessage = "failed";
	}

	virtual void endTest(CppUnit::Test* test)
	{
		fCases++;
		if (fFailed)
			fFailures++;
		std::string message = fMessage;
		for (size_t i = 0; i < message.size(); i++) {
			if (message[i] == '\n')
				message[i] = ' ';
		}
		printf("CE-TEST %s.%s %s %s\n", SUITE, test->getName().c_str(),
			fFailed ? "FAIL" : "PASS",
			fFailed ? message.c_str() : "no failure");
		fflush(stdout);
	}

	int Cases() const { return fCases; }
	int Failures() const { return fFailures; }

private:
	bool			fFailed;
	std::string		fMessage;
	int				fCases;
	int				fFailures;
};


int
main()
{
	CppUnit::Test* suite = CppUnit::TestFactoryRegistry::getRegistry(
		getTestSuiteName()).makeTest();
	CppUnit::TestResult result;
	Listener listener;
	result.addListener(&listener);
	suite->run(&result);

	int failures = listener.Failures();
	bool enough = listener.Cases() >= 24;
	printf("CE-TEST %s.count %s %d cases ran, %d failed (want at least 24)\n",
		SUITE, enough ? "PASS" : "FAIL", listener.Cases(), failures);
	if (!enough)
		failures++;

	printf("CE-SUITE %s DONE failures=%d\n", SUITE, failures);
	delete suite;
	return failures == 0 ? 0 : 1;
}
