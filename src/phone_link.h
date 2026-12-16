#pragma once
#include <QList>
#include <QObject>
#include <QString>
#include <functional>

class QProcess;
class QUrl;
class QWidget;

// **The Hydra on the desktop and the one on the phone, linked** (project.md
// #phone-call-link). What it is for first: a telephone number clicked here
// becomes one question on the phone, and Call there places the call.
//
// This is a client and nothing more. The link itself is fuzznet's, in
// hydra-link, a program of Hydra's own with fuzznet linked in; this asks it
// over its local socket, so that a person's own fuzznet could answer there
// instead one day. On the desktop this starts hydra-link; on the phone the
// notification sorter does (PhoneLink.java), which runs with no window open.
class phone_link : public QObject {
	Q_OBJECT
public:
	struct found_phone {
		QString name;
		QString fingerprint;   // the first 16 hex digits of its key
		QString code;          // what joins it; never shown
	};

	// `dir` is the link's own store, made when it is first needed.
	phone_link(const QString &dir, const QString &helper, QObject *parent = nullptr);
	~phone_link() override;

	// A `tel:` address as the phone takes a number, or empty for one it would
	// refuse: digits after an optional plus. A * or # dials the network's own
	// codes -- forwarding calls, wiping a SIM -- and no page gets to send one.
	static QString number_of(const QUrl &tel);
	// The host key inside an invite, as 64 hex digits; empty for no invite.
	static QString key_in(const QString &code);
	// hydra-link as this Hydra was built or installed with it.
	static QString helper_path();
	static QString default_dir();

	bool paired() const;
	QString phone_name() const;

	// The desktop's half. Each answers through the signals below.
	void start();                      // runs hydra-link, if it is not running
	void look();                       // who on this network offers
	void join(const found_phone &phone);
	void stop_joining();
	void forget();
	void dial(const QString &number);

	// The phone's half: the sorter has been told to serve, and these ask it.
	void offer();
	void let_in(const QString &key);
	void turn_away(const QString &key);
	void end_offer();

	// One request to hydra-link and its one line of answer, or empty.
	void ask(const QString &line, std::function<void(const QString &)> done, int within_ms = 12000);

signals:
	void found(const QList<phone_link::found_phone> &phones);
	void own_fingerprint(const QString &fingerprint);
	void joined(const QString &name);
	void waiting(const QStringList &keys);   // computers asking to be let in
	void said(const QString &text, bool trouble);

private:
	void when_serving(std::function<void()> then, int tries = 50);
	void await_joined(const QString &key, const QString &name, int turn, int left);
	void try_dial(const QString &number, int dialled, int left);
	void watch_waiting(int turn);

	QString   m_dir, m_helper;
	QProcess *m_process = nullptr;
	int       m_turn = 0;   // moved on when what was being awaited no longer is
	int       m_dialled = 0;     // moved on by each number clicked: the last one is wanted
	int       m_forgotten = 0;   // moved on when the phone and the keys for it are
};

// The settings page, for the desktop or for the phone by the build.
QWidget *phone_link_page(phone_link *link);
