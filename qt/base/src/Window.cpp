/*
 * Window.cpp
 * ----------
 * Purpose: The message filter: PreTranslateMessage for key messages, and the
 *          common controls' look where the platform style differs.
 * The OpenMPT source code is released under the BSD license. Read LICENSE for more details.
 */

#include "mfcless/Window.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QPointer>
#include <QtGui/QPainter>
#include <QtWidgets/QApplication>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QMenuBar>
#include <QtWidgets/QProxyStyle>
#include <QtWidgets/QStyleOptionSlider>

namespace mfcless
{

namespace
{

class MessageFilter : public QObject
{
public:
	using QObject::QObject;

	bool eventFilter(QObject *watched, QEvent *e) override
	{
		const QEvent::Type type = e->type();
		if(type == QEvent::WindowBlocked || type == QEvent::WindowUnblocked)
		{
			BlockMenuBar(watched, type == QEvent::WindowBlocked);
			return false;
		}
		const bool key = (type == QEvent::KeyPress || type == QEvent::KeyRelease);
		const bool mouse = (type == QEvent::MouseButtonPress || type == QEvent::MouseButtonRelease || type == QEvent::MouseButtonDblClick || type == QEvent::MouseMove);
		if(!key && !mouse)
			return false;
		auto *widget = qobject_cast<QWidget *>(watched);
		if(!widget)
			return false;
		// Qt delivers an input event to each parent that ignores it; the
		// filter sees each of these deliveries, but the message loop sees the
		// message once.
		auto *ie = static_cast<QInputEvent *>(e);
		const Seen seen{ie, ie->timestamp(), type};
		if(seen == m_last && widget != m_lastReceiver)
			return false;
		m_last = seen;
		m_lastReceiver = widget;
		if(mouse)
			return PreTranslate(widget, MouseMessage(static_cast<QMouseEvent *>(e), widget));
		auto *ke = static_cast<QKeyEvent *>(e);

		// The key state first, so that PreTranslateMessage sees it.
		const KeyInfo info = KeyFromQt(ke);
		if(!(e->type() == QEvent::KeyRelease && ke->isAutoRepeat()))
		{
			if(info.vk)
				SetKeyState(info.vk, e->type() == QEvent::KeyPress, info.scanCode, info.extended);
			if(info.vk != vk::SHIFT && info.vk != vk::CONTROL && info.vk != vk::MENU)
				SyncModifierState(ke->modifiers());
		}

		Message m = KeyMessage(ke, widget);
		if(PreTranslate(widget, m))
			return true;
		// TranslateMessage: a key down that typed characters also queues a
		// WM_CHAR for each, which goes through PreTranslateMessage as well.
		if(m.message == msg::KeyDown || m.message == msg::SysKeyDown)
		{
			const bool sys = (m.message == msg::SysKeyDown);
			for(const QChar c : ke->text())
			{
				m.message = sys ? msg::SysChar : msg::Char;
				m.wParam = c.unicode();
				if(PreTranslate(widget, m))
					return true;
			}
		}
		return false;
	}

private:
	// A window that a modal dialog disables (EnableWindow(FALSE)) draws its
	// menu bar greyed out until the dialog closes.
	static void BlockMenuBar(QObject *watched, bool blocked)
	{
		auto *window = qobject_cast<QWidget *>(watched);
		if(!window || !window->isWindow())
			return;
		for(QMenuBar *bar : window->findChildren<QMenuBar *>())
		{
			if(bar->window() != window)
				continue;
			if(blocked && bar->isEnabled())
			{
				bar->setProperty("mfclessBlocked", true);
				bar->setEnabled(false);
			} else if(!blocked && bar->property("mfclessBlocked").toBool())
			{
				bar->setProperty("mfclessBlocked", QVariant());
				bar->setEnabled(true);
			}
		}
	}

	static Message MouseMessage(QMouseEvent *e, QWidget *widget)
	{
		Message m;
		m.hwnd = widget;
		m.event = e;
		const bool dbl = (e->type() == QEvent::MouseButtonDblClick), up = (e->type() == QEvent::MouseButtonRelease);
		switch(e->type() == QEvent::MouseMove ? Qt::NoButton : e->button())
		{
		case Qt::NoButton: m.message = msg::MouseMove; break;
		case Qt::LeftButton: m.message = dbl ? msg::LButtonDblClk : up ? msg::LButtonUp : msg::LButtonDown; break;
		case Qt::RightButton: m.message = dbl ? msg::RButtonDblClk : up ? msg::RButtonUp : msg::RButtonDown; break;
		case Qt::MiddleButton: m.message = up ? msg::MButtonUp : msg::MButtonDown; break;
		default: m.message = up ? msg::XButtonUp : msg::XButtonDown; break;
		}
		m.wParam = MouseKeyFlags(e->buttons(), e->modifiers());
		const QPoint pt = e->position().toPoint();
		m.lParam = static_cast<intptr_t>(static_cast<uint32_t>(static_cast<uint16_t>(pt.x())) | (static_cast<uint32_t>(static_cast<uint16_t>(pt.y())) << 16));
		return m;
	}

	static bool PreTranslate(QWidget *widget, Message m)
	{
		if(m.message == 0)
			return false;
		// Innermost first, up to the top-level window.
		for(QWidget *w = widget; w; w = w->parentWidget())
		{
			if(auto *window = dynamic_cast<WindowBase *>(w))
			{
				QPointer<QWidget> guard = widget;
				if(window->PreTranslateMessage(&m))
					return true;
				if(!guard)
					return true;
			}
			if(w->isWindow())
				break;
		}
		return false;
	}

	struct Seen
	{
		const QInputEvent *event = nullptr;
		quint64 timestamp = 0;
		QEvent::Type type = QEvent::None;
		bool operator==(const Seen &o) const { return event == o.event && timestamp == o.timestamp && type == o.type; }
	};
	Seen m_last;
	const QWidget *m_lastReceiver = nullptr;
};

} // namespace

// The common controls' look where the platform style differs from it.
class ControlsStyle : public QProxyStyle
{
public:
	using QProxyStyle::QProxyStyle;

	void drawComplexControl(ComplexControl control, const QStyleOptionComplex *option, QPainter *painter, const QWidget *widget) const override
	{
		// A disabled trackbar's thumb is drawn greyed out, as Windows draws it;
		// some styles (Fusion) draw it as an enabled one.
		if(control == CC_Slider && !(option->state & State_Enabled))
		{
			if(const auto *slider = qstyleoption_cast<const QStyleOptionSlider *>(option))
			{
				QStyleOptionSlider rest = *slider;
				rest.subControls &= ~SC_SliderHandle;
				QProxyStyle::drawComplexControl(control, &rest, painter, widget);
				if(slider->subControls & SC_SliderHandle)
				{
					QStyleOptionSlider handle = *slider;
					handle.subControls = SC_SliderHandle;
					painter->save();
					painter->setOpacity(0.45);
					QProxyStyle::drawComplexControl(control, &handle, painter, widget);
					painter->restore();
				}
				return;
			}
		}
		QProxyStyle::drawComplexControl(control, option, painter, widget);
	}

	int styleHint(StyleHint hint, const QStyleOption *option, const QWidget *widget, QStyleHintReturn *returnData) const override
	{
		// Windows dialog buttons (OK, Cancel, Apply, Help) carry no icons.
		if(hint == SH_DialogButtonBox_ButtonsHaveIcons)
			return 0;
		return QProxyStyle::styleHint(hint, option, widget, returnData);
	}
};

void InstallMessageFilter()
{
	if(qobject_cast<QApplication *>(QCoreApplication::instance()) && !dynamic_cast<ControlsStyle *>(QApplication::style()))
	{
		QApplication::setStyle(new ControlsStyle(QApplication::style()->name()));
		// A selection in an unfocused list or tree is drawn in the face colour,
		// as Windows draws it (LVS_SHOWSELALWAYS / TVS_SHOWSELALWAYS).
		QPalette pal = QApplication::palette();
		pal.setColor(QPalette::Inactive, QPalette::Highlight, pal.color(QPalette::Active, QPalette::Button));
		pal.setColor(QPalette::Inactive, QPalette::HighlightedText, pal.color(QPalette::Active, QPalette::ButtonText));
		QApplication::setPalette(pal);
	}
	static MessageFilter *filter = nullptr;
	if(filter || !QCoreApplication::instance())
		return;
	filter = new MessageFilter(QCoreApplication::instance());
	QCoreApplication::instance()->installEventFilter(filter);
}

} // namespace mfcless


namespace mfcless
{

void GotoDlgCtrl(QWidget *w)
{
	if(!w)
		return;
	w->setFocus(Qt::TabFocusReason);
	if(auto *edit = qobject_cast<QLineEdit *>(w))
		edit->selectAll();
}

} // namespace mfcless
