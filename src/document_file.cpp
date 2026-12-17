#include "document_file.h"

#include <QFile>
#include <QSaveFile>

namespace document_file {

bool is_document(const QString &path) { return path.startsWith(QLatin1String("content:")); }

QByteArray whole(QFile &open) {
	QByteArray all;
	for (;;) {
		const QByteArray piece = open.read(1 << 16);
		if (piece.isEmpty())
			return all;
		all += piece;
	}
}

bool write(const QString &path, const QByteArray &bytes, QString *why) {
	bool ok = false;
	if (is_document(path)) {
		QFile out(path);
		ok = out.open(QIODevice::WriteOnly | QIODevice::Truncate) && out.write(bytes) == bytes.size() && out.flush() &&
		     out.resize(bytes.size());
		*why = ok ? QString() : out.errorString();
	} else {
		QSaveFile out(path);
		ok = out.open(QIODevice::WriteOnly) && out.write(bytes) == bytes.size() && out.commit();
		*why = ok ? QString() : out.errorString();
	}
	return ok;
}

}  // namespace document_file
