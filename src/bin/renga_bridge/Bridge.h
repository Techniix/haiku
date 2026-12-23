/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */
#ifndef BRIDGE_H
#define BRIDGE_H


#include <mutex>
#include <string>

#include "Journal.h"
#include "Support.h"
#include "cjson/cJSON.h"


// The Model Context Protocol side: takes one JSON-RPC message, gives back the
// answer. It knows nothing about how messages arrive.
class Bridge {
public:
			// Returns an empty string for a message that gets no answer.
			std::string			Handle(const std::string& message);

private:
			cJSON*				_Dispatch(const std::string& method,
									const cJSON* params, int& errorCode,
									std::string& errorText);
			cJSON*				_ListTools();
			cJSON*				_CallTool(const std::string& name,
									const cJSON* arguments);

			cJSON*				_Status(const Settings& settings);
			cJSON*				_SystemInfo();
			cJSON*				_ReadLog(const Settings& settings,
									const cJSON* arguments);
			cJSON*				_CrashReports(const Settings& settings,
									const cJSON* arguments);
			cJSON*				_RunCommand(const cJSON* arguments);
			cJSON*				_Screenshot(const cJSON* arguments);
			cJSON*				_JournalBegin(const cJSON* arguments);
			cJSON*				_JournalFinish(const cJSON* arguments);

			void				_Audit(const std::string& name,
									const cJSON* arguments, bool allowed);

			Journal				fJournal;
			std::mutex			fAuditLock;
};


#endif	// BRIDGE_H
