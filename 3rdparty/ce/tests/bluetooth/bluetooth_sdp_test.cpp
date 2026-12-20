/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	The SDP element parser of the Bluetooth kit (headers/private/bluetooth/
	SDPBuffer.h, SDPDataIO::ParseNext), fed records as a remote device could
	send them. RenkuOS #252 (3383b431d8, relay M-22 b) bounds the string and
	sequence lengths a remote device gives; before, ParseNext put them in a
	stack array of that length (a 32-bit length off the air), so a record
	saying "4 GB string" overflowed the stack of bluetooth_server's SDP
	thread. QEMU has no Bluetooth controller: the parser runs on memory
	buffers here, as the SDP client runs it on the BMallocIO it read.

	Each case runs in a child process, so that a crash is a failed check:

	  bluetooth_sdp.string_huge     STR32 with length 0xf0000000 and 4 bytes:
	                                an error, no field, no crash
	  bluetooth_sdp.sequence_huge   SEQ32 with size 0x7fffffff: the same
	  bluetooth_sdp.string_short    STR8 with length 50 and 10 bytes: an
	                                error, no field
	  bluetooth_sdp.stream_huge     STR32 0xf0000000 from a stream that is
	                                not positioned (no size known): an error,
	                                bounded by 64 KiB, no crash
	  bluetooth_sdp.string_ok       a valid STR8 and a SEQ8 still parse
*/


#include <DataIO.h>
#include <Message.h>
#include <String.h>

#include <bluetooth/SDPBuffer.h>
#include <bluetooth/sdp.h>

#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>


#define SUITE "bluetooth_sdp"

static int sFailures = 0;


static void
report(const char* name, bool pass, const char* format, ...)
{
	char detail[512];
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


//!	A stream with no size or position, like a socket.
class Stream : public BDataIO {
public:
	Stream(const uint8* data, size_t size)
		: fData(data), fSize(size), fRead(0) {}

	virtual ssize_t Read(void* buffer, size_t size)
	{
		size_t left = fSize - fRead;
		if (size > left)
			size = left;
		memcpy(buffer, fData + fRead, size);
		fRead += size;
		return size;
	}

	virtual ssize_t Write(const void*, size_t) { return B_NOT_SUPPORTED; }

private:
	const uint8*	fData;
	size_t			fSize;
	size_t			fRead;
};


/*!	Parses one element of \a data in a child process. Writes the result to
	\a result: "status <s> fields <n> value <v>", or how the child ended.
	Returns whether the child exited normally.
*/
static bool
parse(const uint8* data, size_t size, bool stream, BString& result)
{
	int pipes[2];
	if (pipe(pipes) != 0) {
		result = "pipe failed";
		return false;
	}
	pid_t child = fork();
	if (child == 0) {
		close(pipes[0]);
		BMemoryIO memory(data, size);
		Stream streamIO(data, size);
		SDPDataIO io(stream ? (BDataIO*)&streamIO : (BDataIO*)&memory);
		BMessage message;
		io.ParseNext(&message, "element");
		const char* value = message.FindString("element");
		const void* raw = NULL;
		ssize_t rawSize = 0;
		message.FindData("element", B_RAW_TYPE, &raw, &rawSize);
		char line[256];
		snprintf(line, sizeof(line), "status %s, fields %d, value \"%s\", "
			"data %zd bytes", strerror(io.ReadingStatus()),
			(int)message.CountNames(B_ANY_TYPE), value != NULL ? value : "",
			raw != NULL ? rawSize : (ssize_t)-1);
		write(pipes[1], line, strlen(line));
		_exit(0);
	}
	close(pipes[1]);
	char line[256] = "";
	ssize_t length = read(pipes[0], line, sizeof(line) - 1);
	if (length > 0)
		line[length] = '\0';
	close(pipes[0]);
	int status = 0;
	waitpid(child, &status, 0);
	if (WIFSIGNALED(status)) {
		result.SetToFormat("child killed by signal %d (%s)",
			WTERMSIG(status), strsignal(WTERMSIG(status)));
		return false;
	}
	result = line;
	return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}


static void
check_rejected(const char* name, const uint8* data, size_t size, bool stream)
{
	BString result;
	bool exited = parse(data, size, stream, result);
	report(name, exited && result.FindFirst("status No error") < 0
		&& result.FindFirst("fields 0") >= 0, "%s", result.String());
}


int
main()
{
	// the SDP client reads from a BMallocIO: a positioned buffer
	static const uint8 kStringHuge[] = { SDP_DATA_STR32, 0xf0, 0, 0, 0,
		'a', 'b', 'c', 'd' };
	check_rejected("string_huge", kStringHuge, sizeof(kStringHuge), false);

	static const uint8 kSequenceHuge[] = { SDP_DATA_SEQ32, 0x7f, 0xff, 0xff,
		0xff, 0x09, 0x00, 0x01 };
	check_rejected("sequence_huge", kSequenceHuge, sizeof(kSequenceHuge),
		false);

	static const uint8 kStringShort[] = { SDP_DATA_STR8, 50,
		'0', '1', '2', '3', '4', '5', '6', '7', '8', '9' };
	check_rejected("string_short", kStringShort, sizeof(kStringShort), false);

	check_rejected("stream_huge", kStringHuge, sizeof(kStringHuge), true);

	static const uint8 kString[] = { SDP_DATA_STR8, 5,
		'R', 'e', 'n', 'g', 'a' };
	static const uint8 kSequence[] = { SDP_DATA_SEQ8, 3, 0x09, 0x00, 0x01 };
	BString string, sequence;
	bool stringExited = parse(kString, sizeof(kString), false, string);
	bool sequenceExited = parse(kSequence, sizeof(kSequence), false,
		sequence);
	report("string_ok", stringExited && sequenceExited
		&& string.FindFirst("value \"Renga\"") >= 0
		&& sequence.FindFirst("data 3 bytes") >= 0,
		"string: %s; sequence: %s", string.String(), sequence.String());

	printf("CE-SUITE %s DONE failures=%d\n", SUITE, sFailures);
	return sFailures == 0 ? 0 : 1;
}
