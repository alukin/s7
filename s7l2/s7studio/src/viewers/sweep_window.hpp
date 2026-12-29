// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission
#pragma once

#include <QWidget>
#include <QStringList>
#include <memory>

namespace s7studio::viewers {

class SweepWindow final : public QWidget {
    Q_OBJECT
public:
    struct LiveRun {
        QByteArray document;
        double durationSeconds;
        QString workingDirectory;
        bool snapTimings = false;
    };
    explicit SweepWindow(const QString& path, QWidget* parent = nullptr);
    explicit SweepWindow(const LiveRun& run, QWidget* parent = nullptr);
    ~SweepWindow() override;

Q_SIGNALS:
    void failed(const QString& message);

private:
    explicit SweepWindow(QWidget* parent);
    struct State;
    std::unique_ptr<State> state_;
};

} // namespace s7studio::viewers
