/*
 * Copyright 2026, Techniix.
 * Distributed under the terms of the MIT License.
 */


/*!	Device names from the PCI and USB ID databases (M-15 item 1): the
	pci.ids and usb.ids files in /boot/system/data/ids, the same files the
	Devices app and listdev compile in (src/data/ids). They are read here
	at run time, once per process and only by a program that asks for a
	name, so programs that link libdriverchoice for other reasons pay
	nothing.

	Format (both files): "vvvv  Vendor name" at the start of a line, then
	"\tdddd  Device name" lines for its devices, "\t\t" lines for
	subsystems. Other top-level lines ("C 02  Network controller", usb.ids'
	"HUT", "L", ...) start sections that are not vendors.
*/


#include <DriverChoice.h>

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include <map>

#include <FindDirectory.h>
#include <Autolock.h>
#include <Locker.h>


namespace DriverChoice {


namespace {


struct IdDatabase {
	bool						loaded = false;
	std::string					text;
	std::map<uint16, size_t>	vendors;	// id -> offset of its line
};


BLocker sLock("device names");
IdDatabase sPCI;
IdDatabase sUSB;


//! The value of four hex digits at \a s, or -1.
int32
hex4(const char* s)
{
	int32 value = 0;
	for (int i = 0; i < 4; i++) {
		char c = s[i];
		int digit;
		if (c >= '0' && c <= '9')
			digit = c - '0';
		else if (c >= 'a' && c <= 'f')
			digit = c - 'a' + 10;
		else if (c >= 'A' && c <= 'F')
			digit = c - 'A' + 10;
		else
			return -1;
		value = value * 16 + digit;
	}
	return value;
}


//! The name after "xxxx  " on the line at \a offset, to the end of line.
std::string
name_at(const std::string& text, size_t offset)
{
	size_t start = offset + 4;
	while (start < text.size() && (text[start] == ' ' || text[start] == '\t'))
		start++;
	size_t end = text.find('\n', start);
	if (end == std::string::npos)
		end = text.size();
	while (end > start && isspace((unsigned char)text[end - 1]))
		end--;
	return text.substr(start, end - start);
}


void
load(IdDatabase& database, const char* file)
{
	database.loaded = true;
	char path[B_PATH_NAME_LENGTH];
	if (find_directory(B_SYSTEM_DATA_DIRECTORY, -1, false, path,
			sizeof(path)) != B_OK) {
		return;
	}
	strlcat(path, "/ids/", sizeof(path));
	strlcat(path, file, sizeof(path));
	FILE* stream = fopen(path, "r");
	if (stream == NULL)
		return;
	char buffer[65536];
	size_t count;
	while ((count = fread(buffer, 1, sizeof(buffer), stream)) > 0)
		database.text.append(buffer, count);
	fclose(stream);

	const std::string& text = database.text;
	size_t offset = 0;
	while (offset < text.size()) {
		size_t end = text.find('\n', offset);
		if (end == std::string::npos)
			end = text.size();
		if (end - offset > 5 && text[offset + 4] == ' ') {
			int32 id = hex4(text.c_str() + offset);
			if (id >= 0 && database.vendors.find(id) == database.vendors.end())
				database.vendors[id] = offset;
		}
		offset = end + 1;
	}
}


IdDatabase*
database_for(const char* bus)
{
	IdDatabase* database;
	const char* file;
	if (bus != NULL && strcmp(bus, "pci") == 0) {
		database = &sPCI;
		file = "pci.ids";
	} else if (bus != NULL && strcmp(bus, "usb") == 0) {
		database = &sUSB;
		file = "usb.ids";
	} else
		return NULL;
	if (!database->loaded)
		load(*database, file);
	return database;
}


bool
ends_with(const std::string& text, const char* suffix)
{
	size_t length = strlen(suffix);
	return text.size() > length
		&& text.compare(text.size() - length, length, suffix) == 0;
}


}	// namespace


std::string
ShortVendorName(const std::string& name)
{
	std::string result = name;
	// "Advanced Micro Devices, Inc. [AMD/ATI]": the name in brackets is the
	// one people know
	if (!result.empty() && result[result.size() - 1] == ']') {
		size_t open = result.rfind('[');
		if (open != std::string::npos && open > 0
			&& result.size() - open > 2) {
			return result.substr(open + 1, result.size() - open - 2);
		}
	}
	static const char* const kSuffixes[] = {
		" and subsidiaries", ", Inc.", " Inc.", ", Inc", " Inc",
		" Corporation", " Corp.", " Corp", " Co., Ltd.", " Co.,Ltd.",
		" Co., Ltd", " Co.,Ltd", " Co. Ltd.", ", Ltd.", " Ltd.", " Ltd",
		" Limited", " GmbH", ",", NULL
	};
	bool changed = true;
	while (changed) {
		changed = false;
		for (int i = 0; kSuffixes[i] != NULL; i++) {
			if (ends_with(result, kSuffixes[i])) {
				result.erase(result.size() - strlen(kSuffixes[i]));
				changed = true;
			}
		}
	}
	return result;
}


std::string
VendorName(const char* bus, uint16 vendor)
{
	BAutolock locker(sLock);
	IdDatabase* database = database_for(bus);
	if (database == NULL)
		return "";
	std::map<uint16, size_t>::const_iterator found
		= database->vendors.find(vendor);
	if (found == database->vendors.end())
		return "";
	return ShortVendorName(name_at(database->text, found->second));
}


std::string
DeviceName(const char* bus, uint16 vendor, uint16 product)
{
	BAutolock locker(sLock);
	IdDatabase* database = database_for(bus);
	if (database == NULL)
		return "";
	std::map<uint16, size_t>::const_iterator found
		= database->vendors.find(vendor);
	if (found == database->vendors.end())
		return "";
	const std::string& text = database->text;
	std::string vendorName = ShortVendorName(name_at(text, found->second));

	// the vendor's block: "\tdddd  name" lines up to the next top-level line
	size_t offset = text.find('\n', found->second);
	while (offset != std::string::npos && offset + 1 < text.size()) {
		offset++;
		char first = text[offset];
		if (first != '\t' && first != '#' && first != '\n')
			break;
		if (first == '\t' && offset + 6 < text.size()
			&& text[offset + 1] != '\t'
			&& hex4(text.c_str() + offset + 1) == product) {
			std::string device = name_at(text, offset + 1);
			if (strncasecmp(device.c_str(), vendorName.c_str(),
					vendorName.size()) == 0) {
				return device;
			}
			return vendorName + " " + device;
		}
		offset = text.find('\n', offset);
	}
	return "";
}


}	// namespace DriverChoice
