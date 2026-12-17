#pragma once

#include "ai_provider.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QPointer>
#include <QStringList>
#include <QUrl>

class QNetworkAccessManager;
class QNetworkReply;

// Local-model backend (architecture doc sec 9.1): Ollama, or any server that
// speaks OpenAI's API as llama.cpp's own does. The probe finds out which of the
// two is at the endpoint (project.md, #model-server). On loopback nothing
// leaves the machine, which is why this is the default when it is reachable --
// but the endpoint is a free-text setting, so that is a question to ask rather
// than a property to assume. See `endpoint_is_local`.
class ollama_provider : public ai_provider {
	Q_OBJECT
public:
	explicit ollama_provider(QObject *parent = nullptr);

	QString name() const override;
	bool available() const override;
	// **Asks the endpoint, which is the thing the base class actually means.**
	// This returned a flat `false`, so it was answering "is this the Ollama
	// backend" while `ai_provider` asks "does anything leave the machine" --
	// and the endpoint above is a free-text field in Settings. Point it at a
	// box on the LAN and three dialogs went on saying, in bold and directly
	// over the Send button, *"local provider; nothing leaves this machine"*
	// before sending a tab tree over the network.
	bool is_external() const override { return !endpoint_is_local(m_endpoint); }

	// Whether what answered last is Ollama, which can also be asked to download
	// a model, to use fewer cores and to let go of its memory. The other kind
	// runs what it was started with.
	bool is_ollama() const { return !m_chat_api; }

	// Whether `url` names this machine.
	//
	// Deliberately narrow: `localhost` and anything under `.localhost` (which
	// RFC 6761 reserves for loopback), or a literal address that is loopback.
	// A name resolving to 127.0.0.1 through `/etc/hosts` reads as remote, and
	// that is the direction to be wrong in -- calling a remote host local
	// leaks a payload, while calling a local host remote costs a review step
	// somebody was about to take anyway. It is also the only answer available
	// without a DNS lookup, and a lookup's answer can change between asking
	// and sending.
	static bool endpoint_is_local(const QUrl &url);
	void send(const QString &system_prompt, const QString &user_prompt) override;
	void cancel() override;

	// Below 100: `num_thread` scaled to this machine's cores, and at 30 and
	// under `keep_alive` 0, so the model leaves memory as soon as it has
	// answered. Ollama reloads the model when the thread count changes, once.
	void set_load(int percent) override { m_load = qBound(10, percent, 100); }
	int  load() const { return m_load; }
	// The options a request carries at `percent` on a machine of `cores`.
	// Separate so it can be checked without a server.
	static QJsonObject load_options(int percent, int cores);

	// **At 30% and under, a smaller model of the same family answers**, where
	// the server has one: the holder's word of 2026-09-01 was that the load
	// knob does whatever can be done, "up to and including loading a cheaper
	// model when that is what lowering memory takes". Same family only -- the
	// name before the ':' -- so a qwen2.5-coder:14b steps down to
	// qwen2.5-coder:7b and never to an unrelated model that reads the prompt
	// differently; one step down, the largest that is still smaller, because
	// the knob asks for less, not for the least. Sizes are Ollama's own, from
	// the probe's /api/tags; without a size for the configured model there is
	// nothing to compare and nothing changes. `name()` says which model is
	// answering, so a turn's log line names it.
	static QString lighter_among(const QString &model, const QStringList &installed,
	                             const QHash<QString, qint64> &sizes);
	// The model a request names now: `model()`, or the lighter one above.
	QString answering_model() const;
	// What `send` posts to each kind, separate so it can be checked without a
	// server.
	QJsonObject chat_body(const QString &system_prompt,
	                      const QString &user_prompt) const;
	QJsonObject request_body(const QString &system_prompt,
	                         const QString &user_prompt) const;

	// **Fixed sampling**, for a check that must give the same verdict
	// twice: a temperature and a seed sent with every request. Unset (the
	// default), the model's own -- under which one model's verdicts on the
	// genocide group changed between two runs a minute apart (2026-12-05).
	void set_sampling(double temperature, int seed) {
		m_temperature = temperature;
		m_seed = seed;
	}
	void set_endpoint(const QUrl &url) { m_endpoint = url; }
	void set_model(const QString &model) { m_model = model; }
	// **Whether the person chose the model**, or Hydra's default stands. An
	// unchosen default that Ollama does not have is replaced, when the server
	// answers, by one it has (`default_among`): the holder's "this page
	// annoys me" stopped at "does not have llama3" on a machine holding
	// llama3.2:3b, qwen and three more (2026-12-06). A chosen one is never
	// replaced -- it is said to be missing instead.
	void set_model_chosen(bool chosen) { m_model_chosen = chosen; }
	// The model an unchosen default resolves to among `installed`: the default
	// itself (with or without ":latest"), else the first of its family
	// ("llama3" finds "llama3.2:3b"), else the first that is not an embedding
	// model; empty when there is none.
	static QString default_among(const QString &wanted, const QStringList &installed);
	QUrl    endpoint() const { return m_endpoint; }
	QString model() const { return m_model; }

	// What the server said it has, from the same `/api/tags` reply the probe
	// already makes. It was being fetched and thrown away: the probe kept one
	// boolean out of a document listing every installed model, so a dialog
	// could announce "Ollama, llama3" while the machine had only qwen -- and
	// the first anyone knew of it was a failed request after pressing Send.
	//
	// Empty until a probe has answered. `has_model` is false in that case too,
	// so a caller must ask `available()` first to tell "not installed" from
	// "not asked yet".
	QStringList models() const { return m_models; }
	// "llama3" and "llama3:latest" are one model, as Ollama has it.
	bool has_model(const QString &name) const {
		return m_models.contains(name) || m_models.contains(name + QStringLiteral(":latest")) ||
		       (name.endsWith(QLatin1String(":latest")) && m_models.contains(name.chopped(7)));
	}

	// Reachable, and the configured model is one the server actually has.
	//
	// **An unprobed list is not an absent model.** `m_models` is empty before
	// the server has answered, and treating that as "not installed" would
	// disable Send on a perfectly good setup -- the same guess-dressed-as-fact
	// that `name()` is careful to avoid.
	bool ready(QString *reason = nullptr) const override;

	// Probes the local server and remembers the answer for available().
	// Asynchronous: probe_finished() follows, and available() is stale until
	// it does.
	void probe();

	// Probe and wait for the answer, up to the probe timeout.
	//
	// Deliberately blocking, which is the right trade here. The backend choice
	// cannot be deferred -- something has to be asked *now* -- and getting it
	// wrong is not symmetric: treating a running local model as absent sends
	// the payload to an external service when it never had to leave the
	// machine. A user-initiated action may cost a moment to avoid that.
	bool probe_now();

	// How long to wait for the local server before giving up on it.
	//
	// Configurable because the right value depends entirely on where the
	// endpoint points. On loopback the answer arrives in about a millisecond
	// and a short timeout costs nothing. A remote host that *drops* packets
	// rather than refusing gives no answer at all, and then the timeout is paid
	// in full every time a dialog that needs a backend is opened -- so the
	// person who moved the endpoint off localhost is the person who needs to be
	// able to change this.
	void set_probe_timeout(int ms) { m_probe_timeout = qMax(100, ms); }
	int  probe_timeout() const { return m_probe_timeout; }

signals:
	void probe_finished(bool reachable);

public:

private:
	void post(const QString &system_prompt, const QString &user_prompt);
	void probe_chat_api(int remaining_ms);
	void read_models(const QJsonArray &list, const QString &key);

	QNetworkAccessManager *m_net = nullptr;
	bool    m_chat_api = false;   // OpenAI's API, not Ollama's own
	QPointer<QNetworkReply> m_reply;
	QUrl    m_endpoint = QUrl("http://localhost:11434");
	int     m_load = 100;
	QString m_model    = "llama3";
	bool    m_model_chosen = false;
	QStringList m_models;
	QHash<QString, qint64> m_sizes;   // bytes, by name, from /api/tags
	bool    m_reachable = false;
	int     m_probe_timeout = 2500;   // milliseconds
	double  m_temperature = -1;   // -1: the model's own
	int     m_seed = -1;
};
