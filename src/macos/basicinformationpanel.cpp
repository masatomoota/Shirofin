/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "basicinformationpanel.h"

#include <KLocalizedString>

#include <QDateTime>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QLocale>
#include <QMimeDatabase>
#include <QVBoxLayout>

#include <sys/stat.h>

BasicInformationPanel::BasicInformationPanel(QWidget *parent)
    : QWidget(parent)
{
    auto *layout = new QVBoxLayout(this);
    auto *heading = new QHBoxLayout;
    m_iconLabel = new QLabel(this);
    m_iconLabel->setFixedSize(64, 64);
    m_iconLabel->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    m_nameLabel = new QLabel(this);
    m_nameLabel->setTextFormat(Qt::PlainText);
    m_nameLabel->setWordWrap(true);
    heading->addWidget(m_iconLabel, 0, Qt::AlignTop);
    heading->addWidget(m_nameLabel, 1, Qt::AlignTop);
    layout->addLayout(heading);

    auto *details = new QFormLayout;
    m_typeLabel = new QLabel(this);
    m_sizeLabel = new QLabel(this);
    m_modifiedLabel = new QLabel(this);
    m_typeLabel->setTextFormat(Qt::PlainText);
    m_typeLabel->setWordWrap(true);
    m_modifiedLabel->setWordWrap(true);
    details->addRow(i18nc("@label", "Type"), m_typeLabel);
    details->addRow(i18nc("@label", "Size"), m_sizeLabel);
    details->addRow(i18nc("@label", "Modified"), m_modifiedLabel);
    layout->addLayout(details);
    layout->addStretch(1);
    setSelection({});
}

void BasicInformationPanel::setSelection(const KFileItemList &selection)
{
    if (selection.size() != 1) {
        m_iconLabel->clear();
        m_nameLabel->setText(i18ncp("@label", "%1 item selected", "%1 items selected", selection.size()));
        m_typeLabel->clear();
        m_sizeLabel->clear();
        m_modifiedLabel->clear();
        return;
    }

    // Avoid resolving a type by opening a remote or online-only file.
    const KFileItem &item = selection.constFirst();
    const auto entry = item.entry();
    const QMimeDatabase db;
    const bool isDirectory = S_ISDIR(entry.numberValue(KIO::UDSEntry::UDS_FILE_TYPE, 0));
    const auto type = isDirectory ? db.mimeTypeForName(QStringLiteral("inode/directory"))
                                  : db.mimeTypeForFile(item.name(), QMimeDatabase::MatchExtension);
    m_iconLabel->setPixmap(QIcon::fromTheme(type.iconName(), QIcon::fromTheme(type.genericIconName())).pixmap(m_iconLabel->size()));
    m_nameLabel->setText(item.name());
    m_typeLabel->setText(type.comment());
    const auto bytes = entry.numberValue(KIO::UDSEntry::UDS_SIZE, -1);
    m_sizeLabel->setText(!isDirectory && bytes >= 0 ? QLocale().formattedDataSize(bytes) : QString());
    const auto modified = entry.numberValue(KIO::UDSEntry::UDS_MODIFICATION_TIME, -1);
    m_modifiedLabel->setText(modified >= 0 ? QLocale().toString(QDateTime::fromSecsSinceEpoch(modified), QLocale::ShortFormat) : QString());
}
