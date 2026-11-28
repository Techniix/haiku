/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

// libthread_tls_reuse.so (thread_tls_test)
#include "thread_tls_lib.h"

THREAD_TLS_LIB(tls_reuse, 0x52455553u, 512)
