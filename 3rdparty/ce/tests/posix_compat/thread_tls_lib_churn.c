/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

// libthread_tls_churn.so (thread_tls_test): copied to many file names by
// the test, so that it loads as many distinct TLS modules.
#include "thread_tls_lib.h"

THREAD_TLS_LIB(tls_churn, 0x4348524eu, 64)
