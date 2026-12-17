#pragma once

#include <QObject>

class QAction;
class QMenu;
class QSystemTrayIcon;

// Hydra's icon in the desktop's tray, there while its window is closed and it
// is still running (project.md, #tray): the way back, and the way out.
class tray : public QObject {
	Q_OBJECT
public:
	explicit tray(QObject *parent = nullptr);

	// Whether this desktop has a tray to be found in. Without one a window
	// that only hid would be lost, so nobody may stay.
	static bool available();
	// For a suite, whose display has none: -1 asks the desktop again.
	static void assume_for_test(int there);

	// `watching`: what it stays for, said in the tooltip; `messenger`:
	// whether Messenger can be opened from it.
	void show(const QString &watching, bool messenger);
	void hide();
	bool shown() const;

signals:
	void open();        // the icon pressed, or Open Hydra
	void messenger();
	void quit();

private:
	QSystemTrayIcon *m_icon;
	QMenu           *m_menu;
	QAction         *m_messenger;
};
