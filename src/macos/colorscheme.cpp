// SPDX-License-Identifier: GPL-2.0-or-later

#include "colorscheme.h"

#include <KActionMenu>
#include <KColorSchemeManager>
#include <KColorSchemeModel>
#include <KLocalizedString>

#include <QActionGroup>
#include <QGuiApplication>
#include <QIcon>
#include <QMenu>
#include <QPalette>
#include <QPointer>
#include <QStyleHints>

#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
#include <QAccessibilityHints>
#endif

namespace
{
class ColorSchemeController final : public QObject
{
    Q_OBJECT

public:
    explicit ColorSchemeController(QGuiApplication *app)
        : QObject(app)
        , m_manager(KColorSchemeManager::instance())
        , m_styleHints(app->styleHints())
        , m_selection(m_manager->activeSchemeId())
    {
        // In system mode the effective Breeze scheme changes without changing the saved selection.
        m_manager->setAutosaveChanges(false);
        connect(m_styleHints, &QStyleHints::colorSchemeChanged, this, &ColorSchemeController::updateSystemPalette);
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
        connect(m_styleHints->accessibility(), &QAccessibilityHints::contrastPreferenceChanged, this, &ColorSchemeController::updateSystemPalette);
#endif
        applySelection();
    }

    KActionMenu *createMenu(QObject *parent)
    {
        auto *menu = new KActionMenu(parent);
        auto *group = new QActionGroup(menu);
        connect(group, &QActionGroup::triggered, this, [this](QAction *action) {
            const QString id = action->data().toString();
            if (m_selection != id) {
                m_selection = id;
                applySelection();
                m_manager->saveSchemeIdToConfigFile(m_selection);
                Q_EMIT selectionChanged(m_selection);
            }
        });

        const auto *model = m_manager->model();
        for (int row = 0; row < model->rowCount(); ++row) {
            const auto index = model->index(row, 0);
            const QString id = index.data(KColorSchemeModel::IdRole).toString();
            const QString name = id.isEmpty() ? i18nc("@action:inmenu", "Follow System Appearance") : index.data(KColorSchemeModel::NameRole).toString();
            auto *action = new QAction(name, menu);
            action->setObjectName(QStringLiteral("mac_color_scheme_") + (id.isEmpty() ? QStringLiteral("system") : id));
            action->setData(id);
            action->setActionGroup(group);
            action->setCheckable(true);
            action->setChecked(id == m_selection);
            menu->addAction(action);
            connect(this, &ColorSchemeController::selectionChanged, action, [action, id](const QString &selection) {
                if (selection == id) {
                    action->setChecked(true);
                }
            });
            connect(menu->menu(), &QMenu::aboutToShow, action, [action, id] {
                if (action->icon().isNull()) {
                    const auto index = KColorSchemeManager::instance()->indexForSchemeId(id);
                    action->setIcon(index.data(KColorSchemeModel::IconRole).value<QIcon>());
                }
            });
        }
        return menu;
    }

Q_SIGNALS:
    void selectionChanged(const QString &selection);

private:
    void applySelection()
    {
        if (m_selection.isEmpty()) {
            m_styleHints->unsetColorScheme();
            updateSystemPalette();
            return;
        }

        m_manager->activateSchemeId(m_selection);
        const QPalette palette = QGuiApplication::palette();
        const bool dark = qGray(palette.window().color().rgb()) < qGray(palette.windowText().color().rgb());
        // Cocoa applies this scheme to the title bar and native controls across the application.
        m_styleHints->setColorScheme(dark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
    }

    void updateSystemPalette()
    {
        if (!m_selection.isEmpty()) {
            return;
        }

#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
        if (m_styleHints->accessibility()->contrastPreference() == Qt::ContrastPreference::HighContrast) {
            m_manager->activateSchemeId(QString());
            return;
        }
#endif

        // KF's automatic selection defers to any existing KDE_COLOR_SCHEME_PATH,
        // including the path it set for the previous appearance.
        const QString id = m_styleHints->colorScheme() == Qt::ColorScheme::Dark ? QStringLiteral("BreezeDark") : QStringLiteral("BreezeLight");
        if (m_manager->activeSchemeId() != id) {
            m_manager->activateSchemeId(id);
        }
    }

    KColorSchemeManager *const m_manager;
    QStyleHints *const m_styleHints;
    QString m_selection;
};

ColorSchemeController *controller()
{
    static QPointer<ColorSchemeController> instance;
    if (!instance) {
        instance = new ColorSchemeController(qGuiApp);
    }
    return instance;
}
}

void MacColorScheme::initialize()
{
    controller();
}

KActionMenu *MacColorScheme::createMenu(QObject *parent)
{
    return controller()->createMenu(parent);
}

#include "colorscheme.moc"
