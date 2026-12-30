#pragma once

#include <QFileInfo>
#include <functional>
#include <QListWidget>
#include <QPainter>
#include <QPainterPath>
#include <QStackedWidget>
#include <QTimer>
#include <QTreeWidget>

namespace videovault::app {

class GalleryPreview final : public QWidget {
public:
    GalleryPreview(QTreeWidget* details, QListWidget* icons, QStackedWidget* galleryStack,
                   QWidget* parent)
        : QWidget(parent), details_(details), icons_(icons), stack_(galleryStack) {
        setObjectName(QStringLiteral("GalleryPreview"));
        refresh_.setSingleShot(true);
        connect(&refresh_, &QTimer::timeout, this, &GalleryPreview::refresh);
        // Both models receive thumbnail and metadata updates in batches.
        auto schedule = [this] {
            if (isVisible() && !refresh_.isActive()) {
                refresh_.start(0);
            }
        };
        connect(stack_, &QStackedWidget::currentChanged, this, schedule);
        connect(details_, &QTreeWidget::itemSelectionChanged, this, schedule);
        connect(icons_, &QListWidget::itemSelectionChanged, this, schedule);
        for (auto* model : {details_->model(), icons_->model()}) {
            connect(model, &QAbstractItemModel::dataChanged, this, schedule);
            connect(model, &QAbstractItemModel::modelReset, this, schedule);
            connect(model, &QAbstractItemModel::rowsRemoved, this, schedule);
        }
    }

    std::function<void()> onShown;

    void clear() {
        refresh_.stop();
        thumbnail_ = {};
        title_.clear();
        info_.clear();
        setToolTip({});
        setAccessibleName(tr("No selection"));
        update();
    }

protected:
    void showEvent(QShowEvent* event) override {
        QWidget::showEvent(event);
        refresh();
        if (onShown) onShown();
    }

    void hideEvent(QHideEvent* event) override {
        clear();
        QWidget::hideEvent(event);
    }

    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.fillRect(rect(), palette().color(QPalette::Button));
        const QColor foreground = palette().color(QPalette::WindowText);
        QColor muted = foreground;
        muted.setAlpha(160);
        QColor divider = foreground;
        divider.setAlpha(24);
        painter.setPen(divider);
        painter.drawLine(0, 0, 0, height());

        constexpr int inset = 16;
        const int available = width() - 2 * inset;
        if (available <= 0) {
            return;
        }
        if (title_.isEmpty()) {
            painter.setPen(muted);
            painter.drawText(rect(), Qt::AlignCenter, tr("No selection"));
            return;
        }

        const QFontMetrics metrics(font());
        const int line = metrics.height() + 9;
        int y = inset;
        if (!thumbnail_.isNull()) {
            const int room = qMin(available, height() - 2 * inset - line * (static_cast<int>(info_.size()) + 2));
            if (room > 40) {
                const QSize size = thumbnail_.size().scaled(available, room, Qt::KeepAspectRatio);
                const QRect target((width() - size.width()) / 2, y, size.width(), size.height());
                painter.save();
                painter.setRenderHint(QPainter::Antialiasing);
                painter.setRenderHint(QPainter::SmoothPixmapTransform);
                QPainterPath clip;
                clip.addRoundedRect(target, 7, 7);
                painter.setClipPath(clip);
                painter.drawPixmap(target, thumbnail_);
                painter.restore();
                y += size.height() + 10;
            }
        }

        QFont heading = font();
        heading.setWeight(QFont::DemiBold);
        painter.setFont(heading);
        painter.setPen(foreground);
        painter.drawText(QRect(inset, y, available, line), Qt::AlignVCenter | Qt::AlignLeft,
                         QFontMetrics(heading).elidedText(title_, Qt::ElideMiddle, available));
        painter.setFont(font());
        y += line + 8;
        painter.setPen(muted);
        painter.drawText(QRect(inset, y, available, line), Qt::AlignVCenter | Qt::AlignLeft, tr("Info"));
        y += line;
        int labelWidth = 0;
        for (const auto& entry : info_) {
            labelWidth = qMax(labelWidth, metrics.horizontalAdvance(entry.first));
        }
        const int valueWidth = available - labelWidth - 12;
        for (const auto& entry : info_) {
            painter.setPen(muted);
            painter.drawText(QRect(inset, y, labelWidth, line), Qt::AlignVCenter | Qt::AlignLeft, entry.first);
            painter.setPen(foreground);
            painter.drawText(QRect(inset + labelWidth + 12, y, valueWidth, line),
                             Qt::AlignVCenter | Qt::AlignLeft,
                             metrics.elidedText(entry.second, Qt::ElideRight, valueWidth));
            y += line;
        }
    }

private:
    void refresh() {
        clear();
        const bool detailsActive = stack_->currentWidget() == details_;
        QTreeWidgetItem* row = nullptr;
        QListWidgetItem* tile = nullptr;
        int count;
        if (detailsActive) {
            const auto selected = details_->selectedItems();
            count = selected.size();
            row = selected.value(0);
        } else {
            const auto selected = icons_->selectedItems();
            count = selected.size();
            tile = selected.value(0);
        }
        if (count == 0) {
            return;
        }
        if (count > 1) {
            title_ = tr("%1 items selected").arg(count);
            setAccessibleName(title_);
            return;
        }

        // Sorting is independent in the two views. Match the vault ID and item kind.
        if (row) {
            for (int i = 0; i < icons_->count(); ++i) {
                auto* candidate = icons_->item(i);
                if (candidate->data(Qt::UserRole + 24) == row->data(0, Qt::UserRole + 24)
                    && candidate->data(Qt::UserRole) == row->data(0, Qt::UserRole)
                    && candidate->data(Qt::UserRole + 12) == row->data(0, Qt::UserRole + 12)) {
                    tile = candidate;
                    break;
                }
            }
        } else {
            for (int i = 0; i < details_->topLevelItemCount(); ++i) {
                auto* candidate = details_->topLevelItem(i);
                if (candidate->data(0, Qt::UserRole + 24) == tile->data(Qt::UserRole + 24)
                    && candidate->data(0, Qt::UserRole) == tile->data(Qt::UserRole)
                    && candidate->data(0, Qt::UserRole + 12) == tile->data(Qt::UserRole + 12)) {
                    row = candidate;
                    break;
                }
            }
        }
        title_ = detailsActive ? row->text(0) : tile->data(Qt::UserRole + 1).toString();
        if (tile) {
            thumbnail_ = tile->data(Qt::UserRole + 4).value<QPixmap>();
        }
        QString description = title_;
        auto add = [&](const QString& label, const QString& value) {
            if (!value.isEmpty() && value != QStringLiteral("\u2026")) {
                info_.append(qMakePair(label, value));
                description += QStringLiteral("\n%1: %2").arg(label, value);
            }
        };
        const int kind = detailsActive ? row->data(0, Qt::UserRole + 12).toInt()
                                       : tile->data(Qt::UserRole + 12).toInt();
        if (kind == 0 || kind == 11) {
            const QString suffix = QFileInfo(title_).suffix().toUpper();
            const auto detected = tile ? tile->data(Qt::UserRole + 26).toString() : QString();
            add(tr("Type"), !detected.isEmpty() ? detected : suffix.isEmpty() ? tr("File") : suffix);
            if (kind == 11 && tile) {
                add(tr("Artist"), tile->data(Qt::UserRole + 13).toString());
                add(tr("Album"), tile->data(Qt::UserRole + 27).toString());
                add(tr("Title"), tile->data(Qt::UserRole + 14).toString());
            }
            add(tr("Tags"), row ? row->text(5) : tile->data(Qt::UserRole + 2).toString());
            add(tr("Size"), row ? row->text(1) : tile->data(Qt::UserRole + 5).toString());
            if (row) {
                add(tr("Dimensions"), row->text(3));
                add(tr("Duration"), row->text(2));
                add(tr("Codec"), row->text(4));
                add(kind == 11 ? tr("Modified") : tr("Imported"), row->text(6));
            }
        } else if (tile) {
            add(tr("Contents"), tile->data(Qt::UserRole + 5).toString());
        }
        setToolTip(description);
        setAccessibleName(description);
    }

    QTreeWidget* details_;
    QListWidget* icons_;
    QStackedWidget* stack_;
    QTimer refresh_;
    QPixmap thumbnail_;
    QString title_;
    QList<QPair<QString, QString>> info_;
};

} // namespace videovault::app
