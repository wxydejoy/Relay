#ifndef PROCESSSELECTORCARD_H
#define PROCESSSELECTORCARD_H

#include <QFrame>
#include <QStringList>

class QLabel;
class QLineEdit;
class QListWidget;
class QListWidgetItem;

// 可复用的「监控进程」卡片：勾选列表 + 自定义进程增删 + 计数提示。
// 音频页与网卡页各用一个实例，各自持有一份独立的选择与自定义列表。
class ProcessSelectorCard : public QFrame
{
    Q_OBJECT
public:
    explicit ProcessSelectorCard(const QString &title, QWidget *parent = nullptr);

    void setSelectedProcesses(const QStringList &selected);
    QStringList selectedProcesses() const;

    void setCustomProcesses(const QStringList &custom);
    QStringList customProcesses() const { return m_custom; }

    void setListHeight(int height);
    void setHintSuffix(const QString &suffix);   // 追加在“已选 N 项”后面的说明

signals:
    void selectionChanged(const QStringList &selected);
    void customProcessesChanged(const QStringList &custom);

private:
    void rebuild();
    void updateHint();
    void handleItemChanged(QListWidgetItem *item);
    void handleAdd();
    void handleRemove();

    QStringList m_selected;
    QStringList m_custom;
    QString m_hintSuffix;
    bool m_updating = false;

    QListWidget *m_list = nullptr;
    QLineEdit *m_input = nullptr;
    QLabel *m_hint = nullptr;
};

#endif // PROCESSSELECTORCARD_H
