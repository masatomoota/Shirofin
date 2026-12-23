/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "windowsfont.h"

#include <KConfigGroup>
#include <KLocalizedString>
#include <KSharedConfig>

#include <QApplication>
#include <QFontDatabase>
#include <QStringList>

QFont WindowsFont::preferredFont(const QFont &base,
                                 QLocale::Language uiLanguage,
                                 const KConfigGroup &general,
                                 const std::function<bool(const QString &)> &hasFamily)
{
    // Let Qt choose the typeface and regional glyphs for other UI languages.
    if (uiLanguage != QLocale::Japanese) {
        return base;
    }
    // Honour an explicit KDE choice even without the Plasma platform theme.
    if (general.hasKey("font")) {
        return general.readEntry("font", base);
    }

    // Japanese UI fonts also cover Latin text, keeping mixed file names on one baseline.
    const QStringList candidates{QStringLiteral("Noto Sans JP"),
                                 QStringLiteral("Yu Gothic UI"),
                                 QStringLiteral("Meiryo UI"),
                                 QStringLiteral("Meiryo"),
                                 QStringLiteral("メイリオ")};
    QString preferred;
    for (const auto &candidate : candidates) {
        if (hasFamily(candidate)) {
            preferred = candidate;
            break;
        }
    }
    if (preferred.isEmpty()) {
        return base;
    }

    QStringList families = base.families();
    families.prepend(preferred);
    families.removeDuplicates();
    QFont font(base);
    font.setFamilies(families);
    // 14 logical pixels at 96 DPI. Leave larger and explicitly pixel-sized fonts alone.
    constexpr qreal minimumPointSize = 10.5;
    if (font.pointSizeF() > 0 && font.pointSizeF() < minimumPointSize) {
        font.setPointSizeF(minimumPointSize);
    }
    return font;
}

void WindowsFont::applyApplicationFont()
{
    const QString uiLanguage = KLocalizedString::languages().value(0);
    const QLocale locale = uiLanguage.isEmpty() ? QLocale::system() : QLocale(uiLanguage);
    const KConfigGroup general(KSharedConfig::openConfig(QStringLiteral("kdeglobals"), KConfig::NoGlobals), QStringLiteral("General"));
    const QFont base = QApplication::font();
    const QFont font = preferredFont(base, locale.language(), general, QFontDatabase::hasFamily);
    if (font != base) {
        QApplication::setFont(font);
    }
}
