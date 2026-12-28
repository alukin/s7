// SPDX-FileCopyrightText: Oleksiy Lukin and S7 contributors
// SPDX-License-Identifier: GPL-3.0-or-later WITH LicenseRef-S7-plugin-permission

#pragma once
#include <s7/element_metadata.hpp>
#include <QWidget>
#include <optional>
#include <functional>
#include <vector>
class QTabWidget;
class QPlainTextEdit;
class QCheckBox;
class QHBoxLayout;
class QLabel;
class QFormLayout;
namespace s7studio::ui {
// Metadata-based UI only; runtime metadata remains the validation authority.
class ParameterEditor final : public QWidget {
public:
    ParameterEditor(std::optional<s7::ElementMetadata> metadata, boost::json::object params, QWidget* parent = nullptr);
    bool readParameters(boost::json::object& result, QString& error) const;
    void setSweepActions(const std::function<QString(const s7::ParameterSpec&)>& label,
                         const std::function<void(const s7::ParameterSpec&)>& edit);
    void focusParameter(const QString& name);
    void showError(const QString& error);
private:
    struct Field { s7::ParameterSpec spec; QWidget* editor; QCheckBox* enabled; QHBoxLayout* row; };
    enum Tab { Controls, Parameters, AdvancedJson };
    QWidget* buildForm(std::vector<Field>& fields, bool controls);
    bool readTab(int index, boost::json::object& result, QString& error) const;
    bool validate(boost::json::object& params, QString& error) const;
    void loadForm(const std::vector<Field>& fields, const boost::json::object& params);
    std::optional<s7::ElementMetadata> metadata_;
    boost::json::object original_;
    boost::json::object deploymentSet_; // values set by deployment, exactly as given (no defaults)
    std::vector<Field> fields_;
    std::vector<Field> controls_;
    QTabWidget* tabs_;
    QPlainTextEdit* json_;
    QLabel* error_;
    int previousTab_ = Controls;
};
} // namespace s7studio::ui
