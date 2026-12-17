// Enough of Ollama to answer a probe, and a host that answers nothing.
#pragma once

#include <QByteArray>
#include <QHash>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>
#include <QTcpServer>
#include <QTcpSocket>

// `ollama_provider::probe` asks for `/api/tags` and reads `models[].name` out
// of the answer; nothing else about Ollama is exercised by a probe, so
// nothing else is here.
//
// `models` is settable rather than fixed because `ready()` distinguishes
// "running" from "running and has the model you asked for" -- a stub naming a
// model the provider under test is not configured for reports reachable and
// then refuses, which is a third state and not the one a probe test wants.
// The suites set it from the provider's own `model()` rather than repeating a
// default that lives in `ollama_provider.h`.
class ollama_stub : public QTcpServer {
public:
	QStringList models = { QStringLiteral("llama3") };
	// Bytes per model, sent as /api/tags' "size" where given.
	QHash<QString, qint64> sizes;
	QStringList seen;   // the paths asked for, so a suite can say what ran
	// What /api/generate answers: 404 unless a suite says otherwise.
	int        generate_status = 404;
	QByteArray generate_body;
	// What /v1/chat/completions answers; an `error` in it goes out as a 500.
	QJsonObject chat_answer;

	// Another kind of server: one with OpenAI's API, as llama.cpp's, whose
	// questions go to /v1/chat/completions; and one that has that and lists
	// its models at Ollama's address as well.
	enum class kind { ollama, chat, chat_with_tags } is = kind::ollama;
	QJsonObject asked;   // the last question's body

	// The base url, once listening. Empty when it could not.
	QString start() {
		if (!listen(QHostAddress::LocalHost, 0))
			return QString();
		return QStringLiteral("http://127.0.0.1:%1").arg(serverPort());
	}

protected:
	void incomingConnection(qintptr fd) override {
		auto *s = new QTcpSocket(this);
		s->setSocketDescriptor(fd);
		connect(s, &QTcpSocket::disconnected, this, [this, s] {
			m_buf.remove(s);
			s->deleteLater();
		});
		connect(s, &QTcpSocket::readyRead, this, [this, s] {
			QByteArray &buf = m_buf[s];
			buf += s->readAll();
			const int end = buf.indexOf("\r\n\r\n");
			if (end < 0)
				return;
			const QByteArray head = buf.left(end);
			int length = 0;
			for (const QByteArray &line : head.split('\n'))
				if (line.toLower().startsWith("content-length:"))
					length = line.mid(15).trimmed().toInt();
			if (buf.size() < end + 4 + length)
				return;
			const QByteArray sent = buf.mid(end + 4, length);
			m_buf.remove(s);

			const int sp = head.indexOf(' ') + 1;
			const QString path =
			  QString::fromUtf8(head.mid(sp, head.indexOf(' ', sp) - sp));
			seen << path;
			if (length)
				asked = QJsonDocument::fromJson(sent).object();
			if (is != kind::ollama) {
				QJsonArray data, names;
				for (const QString &m : models) {
					data << QJsonObject{ { "id", m }, { "object", "model" } };
					names << QJsonObject{ { "name", m }, { "model", m } };
				}
				int        status = 200;
				QJsonObject said{ { "object", "list" }, { "data", data } };
				if (path == QLatin1String("/api/tags") && is == kind::chat_with_tags)
					said.insert("models", names);
				else if (path == QLatin1String("/v1/chat/completions"))
					said = chat_answer;
				else if (path != QLatin1String("/v1/models")) {
					status = 404;
					said   = QJsonDocument::fromJson(
					  R"({"error":{"code":404,"message":"File Not Found","type":"not_found_error"}})").object();
				}
				if (said.contains("error") && status == 200)
					status = 500;
				const QByteArray body = QJsonDocument(said).toJson(QJsonDocument::Compact);
				s->write("HTTP/1.1 " + QByteArray::number(status) +
				          " Status\r\nContent-Type: application/json\r\nContent-Length: " +
				          QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
				s->flush();
				s->disconnectFromHost();
				return;
			}

			if (path.startsWith(QLatin1String("/api/generate")) && generate_status != 404) {
				s->write("HTTP/1.1 " + QByteArray::number(generate_status) +
				          " Status\r\nContent-Type: application/json\r\nContent-Length: " +
				          QByteArray::number(generate_body.size()) +
				          "\r\nConnection: close\r\n\r\n" + generate_body);
				s->flush();
				s->disconnectFromHost();
				return;
			}
			if (!path.startsWith(QLatin1String("/api/tags"))) {
				s->write("HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n"
				          "Connection: close\r\n\r\n");
				s->flush();
				s->disconnectFromHost();
				return;
			}

			QJsonArray list;
			for (const QString &m : models) {
				QJsonObject o;
				o.insert("name", m);
				if (sizes.contains(m))
					o.insert("size", double(sizes.value(m)));
				list.append(o);
			}
			QJsonObject root;
			root.insert("models", list);
			const QByteArray body =
			  QJsonDocument(root).toJson(QJsonDocument::Compact);
			s->write("HTTP/1.1 200 OK\r\nContent-Type: application/json"
			          "\r\nContent-Length: " + QByteArray::number(body.size()) +
			          "\r\nConnection: close\r\n\r\n" + body);
			s->flush();
			s->disconnectFromHost();
		});
	}

private:
	QHash<QTcpSocket *, QByteArray> m_buf;
};

// **A closed port and a silent host are different failures**, and only the
// second costs a timeout. A refused connection comes back at once, so a test
// pointed at one measures how fast the kernel says no; the timeout the probe
// configures is only ever spent on a host that accepts and then says nothing.
//
// The sockets are held rather than dropped: closing one would answer.
class blackhole : public QTcpServer {
public:
	QString start() {
		if (!listen(QHostAddress::LocalHost, 0))
			return QString();
		return QStringLiteral("http://127.0.0.1:%1").arg(serverPort());
	}

protected:
	void incomingConnection(qintptr fd) override {
		auto *s = new QTcpSocket(this);   // parented, so it dies with this
		s->setSocketDescriptor(fd);
		m_held << s;
	}

private:
	QList<QTcpSocket *> m_held;
};
