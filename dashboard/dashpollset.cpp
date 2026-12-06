#include "dashpollset.h"
#include "dbc/dbchandler.h"

#include <QCoreApplication>
#include <QMap>
#include <QRegularExpression>

namespace DashPollSet
{

namespace
{
    QString tr(const char *text) { return QCoreApplication::translate("DashPollSet", text); }

    const QRegularExpression &messagePattern()
    {
        static const QRegularExpression re("^OBD2_ECU_([0-9A-F]{3}|[0-9A-F]{8})$", QRegularExpression::CaseInsensitiveOption);
        return re;
    }
}

bool isObdMessage(const QString &messageName)
{
    return messagePattern().match(messageName).hasMatch();
}

bool pidOf(const SignalRef &ref, const DBCHandler *handler, Pid *out)
{
    if (ref.derived) return false;
    const QRegularExpressionMatch message = messagePattern().match(ref.message);
    if (!message.hasMatch()) return false;
    static const QRegularExpression signalPattern("^PID_([0-9A-F]{2})_(.+)$", QRegularExpression::CaseInsensitiveOption);
    const QRegularExpressionMatch signal = signalPattern.match(ref.signal);
    if (!signal.hasMatch() || signal.captured(2).compare("SupportedPids", Qt::CaseInsensitive) == 0) return false;
    Pid pid;
    pid.ecu = message.captured(1).toUInt(nullptr, 16);
    pid.pid = quint8(signal.captured(1).toUInt(nullptr, 16));
    pid.bus = ref.bus;
    if (pid.bus < 0 && handler)
        if (DBCFile *file = const_cast<DBCHandler *>(handler)->getFileByName(ref.file)) pid.bus = file->getAssocBus();
    pid.bus = qMax(0, pid.bus);
    *out = pid;
    return true;
}

bool showsDtcs(const DashLayout &layout)
{
    for (const DashPage &page : layout.pages)
        for (const DashWidgetConfig &w : page.widgets)
            if (w.type == "dtclist" || (w.type == "eventlog" && w.showDtcEvents())) return true;
    for (const DashTrigger &t : layout.triggers)
        if (t.onDtc) return true;
    return false;
}

Result fromLayout(const DashLayout &layout, const DBCHandler *handler)
{
    QList<SignalRef> refs = layout.allSignals();
    for (const DerivedSignal &d : layout.derived)
        for (const DerivedInput &input : d.inputs) refs.append(input.ref);
    for (const DashTrigger &t : layout.triggers)
        for (const DerivedInput &input : t.inputs) refs.append(input.ref);

    //grouped by bus and addressing: one poller polls one bus
    QMap<QPair<int, bool>, QList<Pid>> groups;
    for (const SignalRef &ref : refs)
    {
        Pid pid;
        if (!pidOf(ref, handler, &pid)) continue;
        QList<Pid> &group = groups[qMakePair(pid.bus, pid.ecu > 0x7FF)];
        if (!group.contains(pid)) group.append(pid);
    }

    Result result;
    if (groups.isEmpty()) return result;
    auto best = groups.constBegin();
    for (auto it = groups.constBegin(); it != groups.constEnd(); ++it)
        if (it.value().size() > best.value().size()) best = it;
    for (auto it = groups.constBegin(); it != groups.constEnd(); ++it)
    {
        if (it == best) continue;
        const QString where = it.key().first == best.key().first
                                  ? tr("%1 addressing").arg(it.key().second ? "29-bit" : "11-bit")
                                  : tr("bus %1").arg(it.key().first);
        result.leftOut << (it.value().size() == 1 ? tr("1 PID on %1 left out: one poller, one bus.").arg(where)
                                                  : tr("%1 PIDs on %2 left out: one poller, one bus.")
                                                        .arg(it.value().size()).arg(where));
    }
    result.pids = best.value();
    result.set.bus = best.key().first;
    result.set.addressing29 = best.key().second;
    for (const Pid &pid : result.pids) result.set.items.append({pid.ecu, pid.pid, 0});
    if (showsDtcs(layout)) result.set.dtcIntervalMs = DtcIntervalMs;
    return result;
}

bool isPolled(const Pid &pid, const PollerStatus &poller)
{
    if (!poller.exists || !poller.running || poller.bus != pid.bus || poller.addressing29 != (pid.ecu > 0x7FF))
        return false;
    for (const PollerStatus::Item &item : poller.items)
        if (item.pid == pid.pid && (item.ecuReplyId == pid.ecu || item.ecuReplyId == 0)) return true;
    return false;
}

QString pidText(const Pid &pid)
{
    return tr("PID %1 from %2").arg(QString::number(pid.pid, 16).toUpper().rightJustified(2, '0'),
                                    OBD2PollSet::hexId(pid.ecu));
}

}
