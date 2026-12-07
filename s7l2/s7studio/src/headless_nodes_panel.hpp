// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission

#pragma once

#include <QMap>
#include "network_task_runner.hpp"
#include "node_discovery.hpp"
#include <QSet>
#include <QString>
#include <QVector>
#include <QWidget>

#include <s7/transport.hpp>

class QCheckBox;
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QPlainTextEdit;
class QPushButton;
class QTabWidget;
class QTimer;

namespace s7studio::ui {

class HeadlessNodesPanel : public QWidget
{
    Q_OBJECT

public:
    explicit HeadlessNodesPanel(QWidget* parent = nullptr);

    struct KnownNode {
        QString nodeUuid;
        QString nodeName;
        QString endpoint;
        QString trustState;
        QString dataEndpoint{};
        QString dataSecurity{};
        bool verified = false;
    };
    // Discovered nodes with a known node_uuid, sorted by name.
    [[nodiscard]] auto knownNodes() const -> QVector<KnownNode>;
    // The client certificate configured in the panel (enabled if a certificate is set).
    [[nodiscard]] auto clientTls() const -> s7::transport::TlsConfig;
    // What the panel's fields set: the client certificate for wss:// nodes,
    // and an endpoint to discover nodes from (no refresh).
    void setClientCertificate(const QString& caFile, const QString& certFile, const QString& keyFile);
    // This Studio's embedded node (ADR-030): a node certificate (SAN
    // spiffe://s7/node/<uuid>) and key, with the panel's CA. It gives the
    // embedded node its identity, so elements can be placed on it and its
    // NetSources receive streams from deployed nodes. Enabled if set.
    [[nodiscard]] auto nodeTls() const -> s7::transport::TlsConfig;
    void setNodeCertificate(const QString& certFile, const QString& keyFile);
    void addSeed(const QString& endpoint);

signals:
    void nodeActivated(const QString& endpoint, const QString& nodeUuid, const QString& nodeName);
    // A refresh finished; the node lists show its result.
    void refreshed();

public slots:
    void refreshNow();

private slots:
    void addSeedFromInput();
    void refreshFromButton();
    void removeSelectedSeed();
    void onNodeItemDoubleClicked(QListWidgetItem* item);
    void onAutoRefreshToggled(bool enabled);

private:
    void setupUi();
    void updateNodeLists();
    void updateNetworkOverview();
    void openOrUpdateNodeTab(const NodeSnapshot& node);
    static auto normalizeEndpoint(const QString& raw) -> QString;

    QLineEdit* seedInput_ = nullptr;
    QPushButton* addSeedButton_ = nullptr;
    QPushButton* removeSeedButton_ = nullptr;
    QPushButton* refreshButton_ = nullptr;
    QCheckBox* autoRefreshCheck_ = nullptr;
    QLineEdit* caFileEdit_ = nullptr;
    QLineEdit* certFileEdit_ = nullptr;
    QLineEdit* keyFileEdit_ = nullptr;
    QLineEdit* nodeCertFileEdit_ = nullptr;
    QLineEdit* nodeKeyFileEdit_ = nullptr;
    QListWidget* seedList_ = nullptr;
    QListWidget* trustedList_ = nullptr;
    QListWidget* untrustedList_ = nullptr;
    QTabWidget* tabs_ = nullptr;
    QPlainTextEdit* networkOverview_ = nullptr;
    QTimer* refreshTimer_ = nullptr;

    QMap<QString, NodeSnapshot> nodes_;
    NetworkTaskRunner refreshTask_;
};

} // namespace s7studio::ui

