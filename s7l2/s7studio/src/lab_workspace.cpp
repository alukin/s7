// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission
#include "lab_workspace.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>

namespace s7studio {

QString labsDirectory()
{
    if (const auto overridden = qEnvironmentVariable("S7_LABS_DIR"); !overridden.isEmpty())
        return QDir::cleanPath(QDir(overridden).absolutePath());
    auto documents = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    if (documents.isEmpty()) documents = QDir::homePath();
    return QDir(documents).filePath(QStringLiteral("S7 Labs"));
}

LabCopy labCopyFor(const QString& bundledDiagram, const QString& root)
{
    const QFileInfo diagram(bundledDiagram);
    LabCopy copy;
    copy.folder = QDir(root).filePath(diagram.dir().dirName());
    copy.diagram = QDir(copy.folder).filePath(diagram.fileName());
    copy.exists = QFileInfo(copy.diagram).isFile();
    return copy;
}

QString copyLabFiles(const QString& bundledDiagram, const LabCopy& copy)
{
    const QDir source = QFileInfo(bundledDiagram).dir();
    if (!QDir{}.mkpath(copy.folder))
        return QStringLiteral("Cannot create the lab folder %1.").arg(QDir::toNativeSeparators(copy.folder));
    for (const auto& file : source.entryInfoList(QDir::Files | QDir::Readable)) {
        const auto target = QDir(copy.folder).filePath(file.fileName());
        if (QFileInfo::exists(target)) continue;
        if (!QFile::copy(file.absoluteFilePath(), target))
            return QStringLiteral("Cannot copy %1 to %2.").arg(file.fileName(), QDir::toNativeSeparators(copy.folder));
        // Installed teaching files may be read-only; the student's copy is not.
        QFile::setPermissions(target, QFile::permissions(target) | QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    }
    return {};
}

QString setAsideLabCopy(const LabCopy& copy, QString& error, const QDateTime& now)
{
    const auto base = QStringLiteral("%1 (previous %2)").arg(copy.folder, now.toString(QStringLiteral("yyyy-MM-dd hh.mm.ss")));
    auto target = base;
    for (int n = 2; QFileInfo::exists(target); ++n) target = QStringLiteral("%1 %2").arg(base).arg(n);
    if (!QDir{}.rename(copy.folder, target)) {
        error = QStringLiteral("Cannot rename %1 to %2. Close any program using files in that folder and try again.")
                    .arg(QDir::toNativeSeparators(copy.folder), QDir::toNativeSeparators(target));
        return {};
    }
    return target;
}

}
