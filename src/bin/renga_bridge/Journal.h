/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */
#ifndef JOURNAL_H
#define JOURNAL_H


#include <mutex>
#include <string>
#include <vector>


// What the assistant was doing, written to disk before it does it, so that a
// reset names the step that caused it. One JSON object per line; an entry
// that was started in an earlier boot and never finished was interrupted.
class Journal {
public:
	struct Entry {
		std::string	id;
		std::string	step;
		std::string	note;
		std::string	boot;
		std::string	result;
		long long	started = 0;
		long long	finished = 0;

		bool		Interrupted(const std::string& currentBoot) const
						{ return finished == 0 && boot != currentBoot; }
	};

			// Returns the new entry's ID, empty if it could not be written.
			std::string			Begin(const std::string& step,
									const std::string& note);
			bool				Finish(const std::string& id,
									const std::string& result,
									std::string& error);
			std::vector<Entry>	Entries();

			// How often in a row, up to now, this step ended in a reset.
			int					ResetsInARow(const std::string& step);

private:
			bool				_Append(const std::string& line);
			std::vector<Entry>	_Read();

			std::mutex			fLock;
};


#endif	// JOURNAL_H
