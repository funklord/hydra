#pragma once

#include <QElapsedTimer>
#include <QObject>
#include <QPointer>
#include <QString>

class QMenu;
class QUrl;
class QWidget;
class feed_app;
class feed_window;
class main_window;
class message_store;
class messenger_app;
class messenger_download;
class messenger_fetch;
class messenger_watch;
class messenger_window;
class qtkit_desktop_notifier;
class site_app_host;

// Inside the site-apps component (Kconfig SITE_APPS): the window's side of
// Messenger and the feed -- the store, each app's hidden page, their
// windows, Messenger's background reading and its notifications. The rest
// of hydra reaches it only through site_apps.h.
class site_apps : public QObject {
	Q_OBJECT
public:
	explicit site_apps(main_window *window);

	void add_menu(QMenu *tools_menu);
	void settings_changed();
	void forget();
	void notified(const QUrl &origin);
	bool open_for(const QUrl &origin);
	bool watching() const;
	bool save(QString *why);
	QString read(const QString &thread, int older, bool structure, bool again);
	void read_cancel(const QString &thread);
	QString structure_next();
	QString read_status(const QString &thread);

	void open_messenger();
	void open_feed();

private:
	// **Messenger, natively**: the hidden page and everything that reads it,
	// made the first time anybody needs it.
	void make_messenger();
	// Messenger's page as the settings leave it with its window closed.
	void apply_messenger_background();
	// What earlier sessions kept, before a page starts adding to it.
	void keep_store(const QString &what);
	// Kept as it is read while a site app's window is open, and on close.
	void keep_store_with(QWidget *w, const QString &what);
	void page_wanted();   // Hydra's window back from the tray, for a page

	main_window   *m_window;
	message_store *m_messages = nullptr;
	// Whether a site app has loaded the store this session: until then the
	// one in memory is empty, and saving it would write over the file.
	bool           m_messages_loaded = false;
	messenger_app      *m_messenger          = nullptr;
	site_app_host      *m_messenger_host     = nullptr;
	messenger_fetch    *m_messenger_fetch    = nullptr;
	messenger_download *m_messenger_download = nullptr;
	// A reading asked for while the background reads another conversation:
	// begun when that ends, if somebody still asks about it.
	struct {
		QString thread, failed;
		int     older = 0;
		bool    structure = false, again = false;
		QElapsedTimer asked;
	} m_next_read;
	void begin_next_read();
	messenger_watch    *m_messenger_watch    = nullptr;
	qtkit_desktop_notifier *m_messenger_notifier = nullptr;
	QPointer<messenger_window> m_messenger_window;
	// `hydra --messages --structure` alone, kept until the window exists.
	bool           m_structure_next = false;
	// Facebook wanted a sign-in, and Messenger has not been opened since.
	bool           m_signed_out = false;
	feed_app      *m_feed      = nullptr;
	site_app_host *m_feed_host = nullptr;
	QPointer<feed_window> m_feed_window;
};
