#pragma once

#include <QEvent>
#include <QEventLoop>
#include <QFrame>
#include <QPushButton>
#include <QShortcut>
#include <QFileDialog>
#include <QFileInfo>
#include <QLabel>
#include <QVBoxLayout>

namespace videovault::app {

// Use Qt's file browser as a child of the current window. The enclosing
// overlay owns input while the picker is open, including during a resize.
class WindowFilePicker final : public QWidget {
public:
    static QString getExistingDirectory(QWidget* host, const QString& title,
            const QString& start = {}, QFileDialog::Options options = QFileDialog::ShowDirsOnly) {
        return choose(host, title, start, {}, QFileDialog::Directory, options).value(0);
    }

    static QStringList getOpenFileNames(QWidget* host, const QString& title,
            const QString& start = {}, const QString& filter = {}) {
        return choose(host, title, start, filter, QFileDialog::ExistingFiles);
    }

    static QString getOpenFileName(QWidget* host, const QString& title,
            const QString& start = {}, const QString& filter = {}) {
        return choose(host, title, start, filter, QFileDialog::ExistingFile).value(0);
    }

    static QString getSaveFileName(QWidget* host, const QString& title,
            const QString& start = {}, const QString& filter = {}) {
        return choose(host, title, start, filter, QFileDialog::AnyFile).value(0);
    }

private:
    explicit WindowFilePicker(QWidget* host) : QWidget(host->window()) {
        setObjectName(QStringLiteral("windowFilePicker"));
        setAttribute(Qt::WA_StyledBackground);
        setStyleSheet(QStringLiteral("QWidget#windowFilePicker {background: rgba(0,0,0,115);}"
            "QFrame#filePickerCard {background: palette(window); border: 1px solid palette(mid); border-radius: 10px;}"));
        parentWidget()->installEventFilter(this);
        setGeometry(parentWidget()->rect());
    }

    bool eventFilter(QObject* target, QEvent* event) override {
        if (target == parentWidget() && event->type() == QEvent::Resize) setGeometry(parentWidget()->rect());
        return QWidget::eventFilter(target, event);
    }

    static QStringList choose(QWidget* host, const QString& title, const QString& start,
                              const QString& filter, QFileDialog::FileMode mode,
                              QFileDialog::Options options = {}) {
        WindowFilePicker overlay(host);
        auto* layout = new QVBoxLayout(&overlay);
        layout->setContentsMargins(20, 20, 20, 20);
        auto* card = new QFrame(&overlay);
        card->setObjectName(QStringLiteral("filePickerCard"));
        card->setMaximumSize(940, 650);
        card->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        layout->addWidget(card);
        auto* body = new QVBoxLayout(card);
        auto* heading = new QLabel(title, card);
        heading->setTextFormat(Qt::PlainText);
        body->addWidget(heading);
        QFileDialog picker(card);
        picker.setOptions(options | QFileDialog::DontUseNativeDialog | QFileDialog::DontConfirmOverwrite);
        picker.setWindowFlags(Qt::Widget);
        picker.setFileMode(mode);
        if (!filter.isEmpty()) picker.setNameFilter(filter);
        if (mode == QFileDialog::AnyFile) picker.setAcceptMode(QFileDialog::AcceptSave);
        if (!start.isEmpty()) {
            if (QFileInfo(start).isDir()) picker.setDirectory(start);
            else picker.selectFile(start);
        }
        body->addWidget(&picker);
        QEventLoop loop;
        connect(&picker, &QDialog::finished, &loop, &QEventLoop::exit);
        auto* escape = new QShortcut(QKeySequence(Qt::Key_Escape), &overlay);
        connect(escape, &QShortcut::activated, &loop, &QEventLoop::quit);
        overlay.show();
        overlay.raise();
        picker.show();
        picker.setFocus();
        while (loop.exec() == QDialog::Accepted) {
            const auto files = picker.selectedFiles();
            if (mode != QFileDialog::AnyFile || !QFileInfo::exists(files.value(0))) return files;
            QWidget confirm(card);
            auto* row = new QHBoxLayout(&confirm);
            auto* question = new QLabel(tr("Replace the existing file?"), &confirm);
            auto* cancel = new QPushButton(tr("Cancel"), &confirm);
            auto* replace = new QPushButton(tr("Replace"), &confirm);
            row->addWidget(question);
            row->addWidget(cancel);
            row->addWidget(replace);
            body->addWidget(&confirm);
            connect(cancel, &QPushButton::clicked, &loop, &QEventLoop::quit);
            connect(replace, &QPushButton::clicked, &loop, [&loop] { loop.exit(1); });
            confirm.show();
            cancel->setFocus();
            if (loop.exec() == 1) return files;
            picker.show();
        }
        return {};
    }
};

} // namespace videovault::app
