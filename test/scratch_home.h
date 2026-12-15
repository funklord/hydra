// A home of the test's own, so nothing a suite does lands in the real one.
//
// A download_manager with no directory set uses the desktop's download
// folder, and test_seam's unroutable http job left a 0-byte `big.mp4.part`
// in the holder's ~/Downloads on 2026-12-15. The Makefile's TMPDIR guards
// only `make test`; this guards whoever runs the binary, so it is called
// first in main(), before QCoreApplication reads the environment.
#pragma once

#include <QByteArray>
#include <QDir>
#include <QTemporaryDir>
#include <cstdio>
#include <cstdlib>

inline void scratch_home() {
	static QTemporaryDir home;
	if (!home.isValid()) {
		std::fprintf(stderr, "no scratch home could be made; refusing to "
		                     "run against the real one\n");
		std::exit(2);
	}
	const QByteArray path = QDir(home.path()).absolutePath().toLocal8Bit();
	qputenv("HOME", path);
	qputenv("XDG_CONFIG_HOME", path + "/.config");
	qputenv("XDG_DATA_HOME", path + "/.local/share");
	qputenv("XDG_CACHE_HOME", path + "/.cache");
}
