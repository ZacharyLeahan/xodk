# SPDX-License-Identifier: MIT
# SPDX-FileCopyrightText: 2027 XODK contributors

"""Insert deterministic scheduling points in the actual libc++ mutex methods."""
from pathlib import Path
import sys

source = (Path(__file__).resolve().parents[2] / "src/runtime/c/cxx_threads.cpp").read_text(encoding="utf-8")
methods = source[source.index("int __libcpp_mutex_lock("):source.index("int __libcpp_mutex_destroy(")]
# A competing acquisition can run while the waiter owns the queue lock.
# With a split check/store, interrupt just after seeing the mutex free.
# With a single atomic retry, test competition on either side of it.
split = "        self->held = 1;"
before = split if split in methods else "    free = 0;"
after = "        UnlockQueue(&self->queue);"
if methods.count(before) != 1 or methods.count(after) != 1:
    raise ValueError("Check the retry and queue unlock sites in cxx_threads.cpp")
methods = methods.replace(before, "    if (!afterRetry) {\n        Compete();\n    }\n" + before)
methods = methods.replace(after, "        if (afterRetry)\n            Compete();\n" + after)
Path(sys.argv[1]).write_text(methods, encoding="utf-8")
