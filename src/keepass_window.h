#pragma once

#include <QElapsedTimer>
#include <QObject>
#include <QPointer>

#include <functional>

class QAction;
class QIcon;
class QMenu;
class QToolBar;
class autofill_controller;
class keepass_bridge;
class main_window;
class vault;
class vault_window;
class web_view_backend;

// Inside the KeePassXC component (Kconfig KEEPASS): the window's side of it
// -- the one bridge to KeePassXC, the pairing as this run knows it, the
// toolbar's key and the Passwords menu, and each view's autofill controller
// wired to them. The rest of hydra reaches it only through keepass.h.
class keepass_window : public QObject {
	Q_OBJECT
public:
	explicit keepass_window(main_window *window);

	void add_key(QToolBar *bar, const QIcon &icon);
	void add_menu(QMenu *tools_menu);
	void view_made(web_view_backend *view, const QString &address);
	void reset_key();
	void settings_changed();

	keepass_bridge *bridge() const { return m_bridge; }
	vault          *file() const { return m_vault; }
	// Tools > Passwords > KeePass File, and the key while that is locked.
	void show_vault();

private:
	void toggle();
	// **Connect and the key share one way up**, since a connection does not
	// outlive the program and a pairing does. `ask` is whether a person is
	// here to answer KeePassXC's window.
	void link(bool ask, std::function<void()> then);
	void settled();
	bool link_for_form(std::function<void()> then);
	void ask_to_pair();
	// The Passwords menu's first and last entries, from the live state.
	void refresh_menu();
	void forget_pairing();
	// The autofill controller of the view in front, or null.
	autofill_controller *current_autofill() const;
	// Connect a per-view autofill controller's window-level signals.
	void wire(autofill_controller *c);
	void say(const QString &text, int ms);

	main_window    *m_window;
	keepass_bridge *m_bridge = nullptr;
	// A KeePass file opened here (vault.h): closed until somebody opens one.
	vault          *m_vault = nullptr;
	QPointer<vault_window> m_vault_window;
	bool            m_form_seen = false;   // the page in front has asked
	std::function<void()> m_then;     // set while a link is under way
	bool            m_ask = false;
	// **Whether this run is paired and KeePassXC said so**, set by its answer
	// to a test or a pairing and cleared by an error, so the Passwords menu
	// can say what state it is in rather than always offering to connect.
	bool            m_verified = false;
	QAction        *m_connect = nullptr;
	QAction        *m_forget  = nullptr;
	QAction        *m_key     = nullptr;
	QElapsedTimer   m_failed;
	// The page's autofill controller a person just asked something of, by
	// the key or Generate Password; its next refusal is said on the status
	// bar, and the page's own asking on load is not.
	QPointer<autofill_controller> m_asked;
};
