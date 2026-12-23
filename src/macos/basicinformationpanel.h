/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

#include <KFileItem>

#include <QWidget>

class QLabel;

/** A small, Baloo-independent view of metadata already held by KFileItem. */
class BasicInformationPanel : public QWidget
{
    Q_OBJECT

public:
    explicit BasicInformationPanel(QWidget *parent = nullptr);

public Q_SLOTS:
    void setSelection(const KFileItemList &selection);

private:
    QLabel *m_iconLabel = nullptr;
    QLabel *m_nameLabel = nullptr;
    QLabel *m_typeLabel = nullptr;
    QLabel *m_sizeLabel = nullptr;
    QLabel *m_modifiedLabel = nullptr;
};
