#include "ollama_provider.h"

#include <QElapsedTimer>
#include <QHostAddress>
#include <QJsonArray>

#include <QJsonDocument>
#include <QJsonObject>
#include <QThread>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QEventLoop>
#include <QTimer>

ollama_provider::ollama_provider(QObject *parent) : ai_provider(parent) {
	m_net = new QNetworkAccessManager(this);
	m_net->setTransferTimeout(60000);   // a bound on silence; Qt sets none
	// Longer than an external service's: a local model loads from disk on
	// the first request and runs on whatever share of the CPU it was given,
	// and a 14B proposal here took a minute or two at full load.
	m_reply_timeout = 20 * 60 * 1000;
}

bool ollama_provider::endpoint_is_local(const QUrl &url) {
	const QString scheme = url.scheme().toLower();
	if (scheme != "http" && scheme != "https")
		return false;
	const QString host = url.host().toLower();
	if (host.isEmpty())
		return false;
	if (host == "localhost" || host.endsWith(".localhost"))
		return true;
	// A literal, and only a literal: `QHostAddress(QString)` parses addresses
	// and refuses names, so a hostname falls through to false rather than
	// being resolved here.
	const QHostAddress addr(host);
	return !addr.isNull() && addr.isLoopback();
}

QString ollama_provider::name() const {
	// **Says when the configured model is not there.** Every use of this is a
	// label a person reads -- one shared provider banner and the three
	// "Asking %1..." statuses beneath it -- so the state belongs in it rather
	// than in a copy of the check beside each.
	//
	// The count in that sentence used to be "three dialog banners", and it was
	// true until `provider_note()` collected them into one. Nothing in the
	// commit that did it had any reason to read this file: a present-tense
	// count of how many places do something is a claim about the shape of the
	// tree, and the tree moves without telling the comment. Without this the reorganizer announced "Local model (Ollama,
	// llama3)" on a machine holding only qwen, and the first anyone knew was a
	// failed request after pressing Send.
	//
	// Only when the server has actually answered: `m_models` is empty before a
	// probe, and calling that "not installed" would be a guess dressed as a
	// fact.
	//
	// **And it says where the endpoint is, for the same reason.** "Local
	// model" is a claim about the machine, not about the backend, and it stops
	// being true the moment somebody points the endpoint at another host --
	// which the Settings page invites, and whose own timeout row talks about
	// exactly that case four lines below the field.
	// A lighter model answering at low load is named, with why.
	// llama.cpp's server calls a model by the file it was started with, which
	// is a path: the file's name says which, and the server is asked by all of it.
	const auto shown = [](const QString &model) {
		return model.contains(QLatin1Char('/')) ? model.section(QLatin1Char('/'), -1) : model;
	};
	const QString answering = answering_model();
	const QString which = answering == m_model
	  ? shown(m_model)
	  : QString("%1, lighter than %2 at %3% load").arg(shown(answering), shown(m_model)).arg(m_load);
	const QString what = endpoint_is_local(m_endpoint)
	  ? QString(m_chat_api ? "Local model (%1" : "Local model (Ollama, %1").arg(which)
	  : QString(m_chat_api ? "Model server on %1 (%2" : "Ollama on %1 (%2").arg(m_endpoint.host(), which);
	if (m_reachable && !m_models.isEmpty() && !has_model(m_model))
		return what + QString(" \u2014 not installed)");
	return what + ")";
}

bool ollama_provider::ready(QString *reason) const {
	if (!m_reachable) {
		if (reason)
			*reason = "No local model is answering. Start Ollama, or choose "
			           "another backend in Settings.";
		return false;
	}
	// `has_model` rather than a third copy of the same test. It existed with
	// no caller anywhere while this file asked the question inline twice --
	// the accessor was right and the class it belongs to was not using it.
	if (!m_models.isEmpty() && !has_model(m_model)) {
		if (reason)
			*reason = (m_chat_api
			             ? QString("The model server is running but does not have \"%1\". "
			                       "It has %2: name that in Settings.")
			                 .arg(m_model, m_models.join(QStringLiteral(", ")))
			             : QString("Ollama is running but does not have \"%1\". "
			                       "Pull it, or pick one it has in Settings.")
			                 .arg(m_model));
		return false;
	}
	return true;
}

QString ollama_provider::default_among(const QString &wanted, const QStringList &installed) {
	for (const QString &m : installed)
		if (m == wanted || m == wanted + QStringLiteral(":latest"))
			return m;
	QString family = wanted.section(QLatin1Char(':'), 0, 0);
	while (!family.isEmpty() && (family.back().isDigit() || family.back() == QLatin1Char('.')))
		family.chop(1);
	if (!family.isEmpty())
		for (const QString &m : installed)
			if (m.startsWith(family))
				return m;
	for (const QString &m : installed)
		if (!m.contains(QLatin1String("embed")))
			return m;
	return QString();
}

bool ollama_provider::available() const {
	return m_reachable;
}

void ollama_provider::read_models(const QJsonArray &list, const QString &key) {
	for (const QJsonValue &v : list) {
		const QJsonObject m = v.toObject();
		m_models << m.value(key).toString();
		if (m.contains("size"))
			m_sizes.insert(m_models.last(), qint64(m.value("size").toDouble()));
	}
	// An unchosen default the server does not have: one it does.
	if (!m_model_chosen && !m_models.isEmpty() && !has_model(m_model)) {
		const QString got = default_among(m_model, m_models);
		if (!got.isEmpty())
			m_model = got;
	}
}

void ollama_provider::probe() {
	QNetworkRequest req(m_endpoint.resolved(QUrl("/api/tags")));
	QNetworkReply *reply = m_net->get(req);
	QElapsedTimer since;
	since.start();
	connect(reply, &QNetworkReply::finished, this, [this, reply, since] {
		reply->deleteLater();
		m_reachable = false;
		m_models.clear();
		m_sizes.clear();
		const QJsonObject root = QJsonDocument::fromJson(reply->readAll()).object();
		if (reply->error() == QNetworkReply::NoError) {
			// **An answer here is not yet Ollama**: a server may list its models
			// at Ollama's address for programs that look there, and have nothing
			// at the address Ollama is asked questions at. OpenAI's list, in
			// `data`, is what Ollama's answer does not have.
			m_reachable = true;
			m_chat_api  = root.value("data").isArray();
			if (m_chat_api)
				read_models(root.value("data").toArray(), QStringLiteral("id"));
			else
				read_models(root.value("models").toArray(), QStringLiteral("name"));
		} else if (reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).isValid()) {
			// A server, which knows nothing of Ollama's address.
			probe_chat_api(m_probe_timeout - int(since.elapsed()));
			return;
		}
		emit probe_finished(m_reachable);
	});
	// Don't let a host that never answers hang the probe.
	QTimer::singleShot(m_probe_timeout, reply, [reply] {
		if (reply->isRunning())
			reply->abort();
	});
}

void ollama_provider::probe_chat_api(int remaining_ms) {
	QNetworkReply *reply = m_net->get(QNetworkRequest(m_endpoint.resolved(QUrl("/v1/models"))));
	connect(reply, &QNetworkReply::finished, this, [this, reply] {
		reply->deleteLater();
		const QJsonObject root = QJsonDocument::fromJson(reply->readAll()).object();
		// The list, and not only an answer: any web server has some page here.
		if (reply->error() == QNetworkReply::NoError && root.value("data").isArray()) {
			m_reachable = true;
			m_chat_api  = true;
			read_models(root.value("data").toArray(), QStringLiteral("id"));
		}
		qDebug("ai: %s is %s", qPrintable(m_endpoint.toString(QUrl::RemoveUserInfo)),
		       m_reachable ? "a model server with OpenAI's API" : "a server, and not of models");
		emit probe_finished(m_reachable);
	});
	QTimer::singleShot(qMax(1, remaining_ms), reply, [reply] {
		if (reply->isRunning())
			reply->abort();
	});
}

bool ollama_provider::probe_now() {
	QEventLoop loop;
	connect(this, &ollama_provider::probe_finished, &loop, &QEventLoop::quit);
	// The abort above is what normally ends this, and it produces a real
	// answer rather than a guess. The grace period is only a backstop for the
	// case where the abort itself does not deliver finished() promptly -- so
	// the wait cannot outlive the timeout by anything a user would notice.
	QTimer::singleShot(m_probe_timeout + 500, &loop, &QEventLoop::quit);
	probe();
	loop.exec();
	return m_reachable;
}

QString ollama_provider::lighter_among(const QString &model, const QStringList &installed,
                                       const QHash<QString, qint64> &sizes) {
	// The configured name as the server lists it: "llama3" is "llama3:latest".
	QString self = model;
	if (!sizes.contains(self) && sizes.contains(model + QStringLiteral(":latest")))
		self = model + QStringLiteral(":latest");
	const qint64 own = sizes.value(self, 0);
	if (own <= 0)
		return QString();
	const QString family = self.section(QLatin1Char(':'), 0, 0);
	QString best;
	qint64 best_size = 0;
	for (const QString &m : installed) {
		const qint64 size = sizes.value(m, 0);
		if (m == self || size <= 0 || size >= own ||
		    m.section(QLatin1Char(':'), 0, 0) != family ||
		    m.contains(QLatin1String("embed")))
			continue;
		if (size > best_size) {
			best = m;
			best_size = size;
		}
	}
	return best;
}

QString ollama_provider::answering_model() const {
	if (m_load > 30)
		return m_model;
	const QString lighter = lighter_among(m_model, m_models, m_sizes);
	return lighter.isEmpty() ? m_model : lighter;
}

QJsonObject ollama_provider::request_body(const QString &system_prompt,
                                          const QString &user_prompt) const {
	QJsonObject body;
	body.insert("model",  answering_model());
	body.insert("system", system_prompt);
	body.insert("prompt", user_prompt);
	body.insert("stream", false);
	const QJsonObject load = load_options(m_load, QThread::idealThreadCount());
	QJsonObject options;
	if (load.contains("num_thread"))
		options.insert("num_thread", load.value("num_thread"));
	if (m_temperature >= 0)
		options.insert("temperature", m_temperature);
	if (m_seed >= 0)
		options.insert("seed", m_seed);
	if (!options.isEmpty())
		body.insert("options", options);
	if (load.contains("keep_alive"))
		body.insert("keep_alive", load.value("keep_alive"));
	return body;
}

QJsonObject ollama_provider::chat_body(const QString &system_prompt,
                                       const QString &user_prompt) const {
	QJsonArray messages;
	if (!system_prompt.isEmpty())
		messages << QJsonObject{ { "role", "system" }, { "content", system_prompt } };
	messages << QJsonObject{ { "role", "user" }, { "content", user_prompt } };
	QJsonObject body{ { "model", answering_model() }, { "messages", messages }, { "stream", false } };
	if (m_temperature >= 0)
		body.insert("temperature", m_temperature);
	if (m_seed >= 0)
		body.insert("seed", m_seed);
	return body;
}

void ollama_provider::send(const QString &system_prompt, const QString &user_prompt) {
	cancel();
	post(system_prompt, user_prompt);
}

void ollama_provider::post(const QString &system_prompt, const QString &user_prompt) {
	const bool        chat = m_chat_api;
	const QJsonObject body = chat ? chat_body(system_prompt, user_prompt)
	                              : request_body(system_prompt, user_prompt);

	QNetworkRequest req(m_endpoint.resolved(QUrl(chat ? "/v1/chat/completions" : "/api/generate")));
	req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");

	req.setTransferTimeout(m_reply_timeout);
	m_reply = m_net->post(req, QJsonDocument(body).toJson(QJsonDocument::Compact));
	QNetworkReply *reply = m_reply;
	connect(reply, &QNetworkReply::finished, this, [this, reply, chat, system_prompt, user_prompt] {
		reply->deleteLater();
		// Cancelled is a caller's choice; otherwise a cancelled operation is
		// the transfer timeout, and says so rather than "Operation canceled".
		if (reply->error() == QNetworkReply::OperationCanceledError &&
		    !reply->property("hydra_cancelled").toBool()) {
			emit failed(timed_out());
			return;
		}
		const QString     who = chat ? QStringLiteral("The model server") : QStringLiteral("Ollama");
		const QJsonObject o   = QJsonDocument::fromJson(reply->readAll()).object();
		if (reply->error() != QNetworkReply::NoError) {
			// **The server's own reason, where it gave one.** A 500 said only
			// "Internal Server Error" while the body said why -- on
			// 2026-10-23, that the model could not be loaded for want of
			// GPU memory, which is the one thing a person can act on. Ollama's
			// is a string, OpenAI's an object with the string in it.
			const QJsonValue error  = o.value("error");
			const QString    reason = (error.isObject() ? error.toObject().value("message") : error)
			                            .toString().trimmed();
			// Nothing at Ollama's address, and not Ollama saying that it has no
			// such model: a caller that did not probe first, the model check's.
			if (!chat && reply->error() == QNetworkReply::ContentNotFoundError && !error.isString()) {
				qDebug("ai: nothing at Ollama's address; asking with OpenAI's API");
				m_chat_api = true;
				post(system_prompt, user_prompt);
				return;
			}
			emit failed(reason.isEmpty()
			              ? QString("%1 request failed: %2").arg(who, reply->errorString())
			              : QString("%1 could not answer: %2").arg(who, reason));
			return;
		}
		const QString text = chat
		  ? o.value("choices").toArray().at(0).toObject().value("message").toObject().value("content").toString()
		  : o.value("response").toString();
		if (text.isEmpty())
			emit failed(QString("%1 returned an empty response.").arg(who));
		else
			emit finished(text);
	});
}

void ollama_provider::cancel() {
	if (m_reply && m_reply->isRunning()) {
		m_reply->setProperty("hydra_cancelled", true);
		m_reply->abort();
	}
}

// **Below full, a share of the cores, and at the bottom, no resident model.**
// At 100 nothing is sent and the server decides, which is what it did before
// this existed. A remote endpoint has cores of its own that this cannot see;
// the share is of this machine's, which is the right number for the case the
// knob is for -- a model on the same machine the person is working on.
QJsonObject ollama_provider::load_options(int percent, int cores) {
	QJsonObject o;
	percent = qBound(10, percent, 100);
	if (percent >= 100 || cores < 1)
		return o;
	o.insert("num_thread", qMax(1, (cores * percent + 50) / 100));
	if (percent <= 30)
		o.insert("keep_alive", 0);
	return o;
}

