#pragma once

#include <QObject>

class QAction;
class QMenu;
class kiosk_controller;
class main_window;
class web_view_backend;

// Inside the kiosk component (Kconfig KIOSK): the window's side of kiosk
// mode -- its menu entry, the controller it builds the first time it is
// asked, and the page it handed over. The rest of hydra reaches it only
// through kiosk.h; tests read it here.
class kiosk_mode : public QObject {
	Q_OBJECT
public:
	kiosk_mode(main_window *window, QMenu *view_menu);

	void toggle();
	void leave();
	void refresh_tip();
	bool active() const;
	web_view_backend *view() const;

	QAction *action() const { return m_action; }
	// Null until kiosk mode is first asked for.
	kiosk_controller *controller() const { return m_controller; }

private:
	void build_controller();
	void came_back();

	main_window      *m_window;
	QAction          *m_action     = nullptr;
	kiosk_controller *m_controller = nullptr;
	// What was handed to the stage: the controller has already forgotten it
	// by the time it says it left, so this is the only record.
	web_view_backend *m_handed     = nullptr;
};
