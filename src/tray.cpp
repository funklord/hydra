#include "tray.h"

#include <QAction>
#include <QApplication>
#include <QIcon>
#include <QMenu>
#include <QSystemTrayIcon>

tray::tray(QObject *parent) : QObject(parent), m_icon(new QSystemTrayIcon(this)), m_menu(new QMenu) {
	// Not a child: a menu's parent is a widget, and this has none.
	connect(this, &QObject::destroyed, m_menu, &QObject::deleteLater);
	QAction *first = m_menu->addAction(tr("&Open Hydra"), this, &tray::open);
	first->setObjectName("tray_open");
	m_menu->setDefaultAction(first);
	m_messenger = m_menu->addAction(tr("&Messenger"), this, &tray::messenger);
	m_messenger->setObjectName("tray_messenger");
	m_menu->addSeparator();
	m_menu->addAction(tr("&Quit"), this, &tray::quit)->setObjectName("tray_quit");
	m_icon->setContextMenu(m_menu);
	connect(m_icon, &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason why) {
		if (why == QSystemTrayIcon::Trigger || why == QSystemTrayIcon::DoubleClick)
			emit open();
	});
}

static int s_assumed = -1;

void tray::assume_for_test(int there) { s_assumed = there; }
bool tray::available() { return s_assumed >= 0 ? s_assumed > 0 : QSystemTrayIcon::isSystemTrayAvailable(); }

void tray::show(const QString &watching, bool messenger) {
	QIcon icon = QApplication::windowIcon();
	if (icon.isNull())
		icon = QIcon(QStringLiteral(":/icon/hydra-64.png"));
	m_icon->setIcon(icon);
	m_icon->setToolTip(watching);
	m_messenger->setVisible(messenger);
	m_icon->show();
}

void tray::hide() { m_icon->hide(); }
bool tray::shown() const { return m_icon->isVisible(); }
