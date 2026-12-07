#pragma once

#include <QJsonValue>

#include <algorithm>
#include <cmath>

// **A JSON number as a whole count, without undefined behaviour.**
//
// `qint64(v.toDouble())` is how a size, a timestamp or a byte count was read
// from JSON here, and a double outside qint64's range -- 1e300, which JSON
// writes in five characters, or the infinity a parser makes of 1e400 -- is
// undefined to convert. On x86 it came out as the type's minimum, so a huge
// claim read as a large negative number. The JSON comes from yt-dlp, a
// captured Facebook page and Ollama as well as from this program's own files,
// which a person can edit, so none of it is trusted to be in range.
//
// Not `QJsonValue::toInteger`, which answers the fallback for any number with
// a fraction: yt-dlp's `filesize_approx` and some sites' timestamps are not
// whole, and truncating them is what the casts did and what callers expect.
//
// NaN and an absent value give `fallback`; anything else is truncated and
// clamped to +-2^53, the range a double holds exactly.
inline qint64 json_count(const QJsonValue &v, qint64 fallback = 0) {
	const double d = v.toDouble(double(fallback));
	if (std::isnan(d))
		return fallback;
	constexpr double k_exact = 9007199254740992.0;   // 2^53
	return qint64(std::clamp(d, -k_exact, k_exact));
}
