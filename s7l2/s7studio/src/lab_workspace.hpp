// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission
#pragma once

#include <QDateTime>
#include <QString>

namespace s7studio {

// Students work on their own copy of each bundled lab. The copy lives in
// "<Documents>/S7 Labs/<lab folder>" (or $S7_LABS_DIR/<lab folder>), so its
// diagram can be saved in place and its relative data files (impulse.wav,
// output.wav, ...) are read and written beside it.
QString labsDirectory();

struct LabCopy {
    QString folder;   // The student's copy of the lab folder.
    QString diagram;  // The copied diagram inside it.
    bool exists = false;  // The diagram was already copied by an earlier open.
};

// Where a bundled lab diagram is copied; nothing is created.
LabCopy labCopyFor(const QString& bundledDiagram, const QString& root = labsDirectory());

// Copies each regular file of the bundled lab folder that the copy does not
// have yet, owner-writable. Existing student files are never replaced.
// Returns an empty string on success, otherwise the reason.
QString copyLabFiles(const QString& bundledDiagram, const LabCopy& copy);

// Renames an existing copy to "<folder> (previous <time>)" so that a fresh
// copy can be made; nothing is deleted. Returns the new name, or empty on
// failure with the reason in error.
QString setAsideLabCopy(const LabCopy& copy, QString& error,
                        const QDateTime& now = QDateTime::currentDateTime());

}
