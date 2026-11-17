// N flows sharing one bottleneck with a RED (or FIFO) queue, optionally with ECN.
//
//   s_0 --(rtt_0)--\                                     /-- d_0
//   s_1 --(rtt_1)---- r0 ==== bottleneck (bw / 2ms) ==== r1 --- d_1
//   ...            /    [RED queue disc, ECN optional]   \-- ...
//   s_N --(rtt_N)-/                                       \-- d_N
//
// Each flow has its own congestion control (bbr / cubic), base RTT and start time.
// Output files (in the current directory):
//   goodput.csv          time, per-flow goodput (Mbps) ..., link throughput (Mbps)
//   queue.csv            time, packets in the bottleneck queue (sampled every 10 ms)
//   drops.csv            per-second enqueues, drops and ECN marks at the bottleneck
//   cwnd-f<i>.csv        congestion window changes of flow i (bytes)
//   rtt-f<i>.csv         RTT samples of flow i (ms)
//   retx-f<i>.csv        retransmission times of flow i
//   phase-f<i>.csv       BBR state / ProbeBW phase changes of flow i (BBR flows only)
//   summary.csv          per-flow averages plus queue totals
//
//   ./ns3 run "bbr-multiflow --variant=bbr   --ccas=bbr,bbr,bbr,bbr,bbr"
//   ./ns3 run "bbr-multiflow --variant=bbrv2 --ccas=bbr,cubic,cubic,cubic,cubic --ecn=1"

#include "ns3/applications-module.h"
#include "ns3/core-module.h"
#include "ns3/internet-module.h"
#include "ns3/network-module.h"
#include "ns3/point-to-point-module.h"
#include "ns3/traffic-control-module.h"

#include <fstream>
#include <numeric>
#include <sstream>

using namespace ns3;

NS_LOG_COMPONENT_DEFINE("BbrMultiflow");

// ── Small helpers ────────────────────────────────────────────────────────────

static std::vector<std::string>
Split(const std::string& s)
{
    std::vector<std::string> out;
    std::stringstream ss(s);
    std::string item;
    while (std::getline(ss, item, ','))
    {
        out.push_back(item);
    }
    return out;
}

// A list given with one value is broadcast to all n flows.
static std::vector<double>
ParseList(const std::string& s, uint32_t n)
{
    std::vector<double> v;
    for (const auto& item : Split(s))
    {
        v.push_back(std::stod(item));
    }
    if (v.size() == 1)
    {
        v.assign(n, v[0]);
    }
    NS_ABORT_MSG_IF(v.size() != n, "list '" << s << "' must have 1 or " << n << " values");
    return v;
}

static Ptr<OutputStreamWrapper>
MakeCsv(AsciiTraceHelper& ascii, const std::string& name, const std::string& header)
{
    auto s = ascii.CreateFileStream(name);
    *s->GetStream() << header << "\n";
    return s;
}

// ── Per-flow trace callbacks ─────────────────────────────────────────────────

static void
TraceCwnd(Ptr<OutputStreamWrapper> stream, uint32_t, uint32_t newVal)
{
    *stream->GetStream() << Simulator::Now().GetSeconds() << "," << newVal << "\n";
}

static void
TraceRtt(Ptr<OutputStreamWrapper> stream, Time, Time newVal)
{
    *stream->GetStream() << Simulator::Now().GetSeconds() << "," << newVal.GetMicroSeconds() / 1000.0
                         << "\n";
}

static void
TraceRetx(Ptr<OutputStreamWrapper> stream,
          uint32_t* count,
          const Ptr<const Packet>,
          const TcpHeader&,
          const Address&,
          const Address&,
          const Ptr<const TcpSocketBase>)
{
    ++*count;
    *stream->GetStream() << Simulator::Now().GetSeconds() << ",1\n";
}

static void
TracePhase(Ptr<OutputStreamWrapper> stream, uint32_t state, uint32_t cycle, uint32_t inflightHi)
{
    *stream->GetStream() << Simulator::Now().GetSeconds() << "," << state << "," << cycle << ","
                         << inflightHi << "\n";
}

// ── Bottleneck queue counters ────────────────────────────────────────────────

struct QueueCounters
{
    uint64_t enq{0};
    uint64_t drops{0};
    uint64_t marks{0};
    uint64_t txBytes{0}; // bytes dequeued in the current goodput interval
};

static void
OnEnqueue(QueueCounters* c, Ptr<const QueueDiscItem>)
{
    c->enq++;
}

static void
OnDrop(QueueCounters* c, Ptr<const QueueDiscItem>)
{
    c->drops++;
}

static void
OnMark(QueueCounters* c, Ptr<const QueueDiscItem>, const char*)
{
    c->marks++;
}

static void
OnDequeue(QueueCounters* c, Ptr<const QueueDiscItem> item)
{
    c->txBytes += item->GetSize();
}

// ── Periodic samplers ────────────────────────────────────────────────────────

static void
SampleQueue(Ptr<OutputStreamWrapper> stream, Ptr<QueueDisc> qd, double interval)
{
    *stream->GetStream() << Simulator::Now().GetSeconds() << "," << qd->GetNPackets() << "\n";
    Simulator::Schedule(Seconds(interval), &SampleQueue, stream, qd, interval);
}

static void
SampleDrops(Ptr<OutputStreamWrapper> stream, QueueCounters* c, QueueCounters* last)
{
    *stream->GetStream() << Simulator::Now().GetSeconds() << "," << c->enq - last->enq << ","
                         << c->drops - last->drops << "," << c->marks - last->marks << "\n";
    last->enq = c->enq;
    last->drops = c->drops;
    last->marks = c->marks;
    Simulator::Schedule(Seconds(1.0), &SampleDrops, stream, c, last);
}

static void
SampleGoodput(Ptr<OutputStreamWrapper> stream,
              std::vector<Ptr<PacketSink>>* sinks,
              std::vector<uint64_t>* lastRx,
              QueueCounters* c,
              double interval)
{
    *stream->GetStream() << Simulator::Now().GetSeconds();
    for (size_t i = 0; i < sinks->size(); ++i)
    {
        uint64_t cur = (*sinks)[i]->GetTotalRx();
        *stream->GetStream() << "," << ((cur - (*lastRx)[i]) * 8.0) / (interval * 1e6);
        (*lastRx)[i] = cur;
    }
    *stream->GetStream() << "," << (c->txBytes * 8.0) / (interval * 1e6) << "\n";
    c->txBytes = 0;
    Simulator::Schedule(Seconds(interval), &SampleGoodput, stream, sinks, lastRx, c, interval);
}

int
main(int argc, char* argv[])
{
    std::string variant = "bbr"; // BBR flavour used by every "bbr" flow: bbr (v1) or bbrv2
    std::string ccas = "bbr,bbr,bbr,bbr,bbr";
    std::string rtts = "100";   // base RTT per flow in ms (one value = same for all)
    std::string starts = "1";   // start time per flow in s (one value = same for all)
    std::string bw = "10Mbps";
    std::string queueType = "red"; // red or fifo
    uint32_t qLimit = 330;         // bottleneck queue limit (packets)
    double minTh = 40;             // RED min threshold (packets)
    double maxTh = 120;            // RED max threshold (packets)
    double lInterm = 10;           // RED max marking/drop probability = 1 / LInterm
    bool ecn = false;
    double simTime = 100.0;
    double interval = 0.1; // goodput sampling interval (s)

    CommandLine cmd;
    cmd.AddValue("variant", "BBR flavour for 'bbr' flows: bbr (BBRv1) or bbrv2", variant);
    cmd.AddValue("ccas", "Comma list of congestion controls, one per flow: bbr or cubic", ccas);
    cmd.AddValue("rtts", "Comma list of base RTTs in ms (one value = all flows)", rtts);
    cmd.AddValue("starts", "Comma list of start times in s (one value = all flows)", starts);
    cmd.AddValue("bw", "Bottleneck rate", bw);
    cmd.AddValue("queue", "Bottleneck queue discipline: red or fifo", queueType);
    cmd.AddValue("qLimit", "Bottleneck queue limit in packets", qLimit);
    cmd.AddValue("minTh", "RED MinTh in packets", minTh);
    cmd.AddValue("maxTh", "RED MaxTh in packets", maxTh);
    cmd.AddValue("lInterm", "RED LInterm (max probability = 1/LInterm)", lInterm);
    cmd.AddValue("ecn", "Enable ECN (RED marks, hosts negotiate ECN, BBRv2 reacts)", ecn);
    cmd.AddValue("simTime", "Simulation duration in seconds", simTime);
    cmd.AddValue("interval", "Goodput sampling interval in seconds", interval);
    cmd.Parse(argc, argv);

    std::vector<std::string> cca = Split(ccas);
    uint32_t n = cca.size();
    std::vector<double> rtt = ParseList(rtts, n);
    std::vector<double> start = ParseList(starts, n);
    NS_ABORT_MSG_IF(variant != "bbr" && variant != "bbrv2", "variant must be bbr or bbrv2");

    // ── Socket / CCA defaults ────────────────────────────────────────────────
    Config::SetDefault("ns3::TcpSocket::SndBufSize", UintegerValue(8 * 1024 * 1024));
    Config::SetDefault("ns3::TcpSocket::RcvBufSize", UintegerValue(8 * 1024 * 1024));
    Config::SetDefault("ns3::TcpSocket::SegmentSize", UintegerValue(1448));
    Config::SetDefault("ns3::TcpBbr::BBRVariant", StringValue(variant == "bbrv2" ? "BBR V2" : "BBR"));
    Config::SetDefault("ns3::TcpBbr::EnableEcn", BooleanValue(ecn));
    if (ecn)
    {
        Config::SetDefault("ns3::TcpSocketBase::UseEcn", StringValue("On"));
    }

    // ── Topology ─────────────────────────────────────────────────────────────
    NodeContainer senders;
    senders.Create(n);
    NodeContainer routers;
    routers.Create(2);
    NodeContainer receivers;
    receivers.Create(n);

    PointToPointHelper bottleneck;
    bottleneck.SetDeviceAttribute("DataRate", StringValue(bw));
    bottleneck.SetChannelAttribute("Delay", StringValue("2ms"));
    // Keep the device queue tiny so the backlog builds in the queue disc.
    bottleneck.SetQueue("ns3::DropTailQueue<Packet>", "MaxSize", StringValue("1p"));
    NetDeviceContainer dBn = bottleneck.Install(routers.Get(0), routers.Get(1));

    PointToPointHelper edge;
    edge.SetDeviceAttribute("DataRate", StringValue("1Gbps"));
    edge.SetChannelAttribute("Delay", StringValue("1ms"));

    std::vector<NetDeviceContainer> dS(n);
    std::vector<NetDeviceContainer> dD(n);
    for (uint32_t i = 0; i < n; ++i)
    {
        // base RTT = 2 * (access + 2 ms bottleneck + 1 ms edge)
        double access = rtt[i] / 2.0 - 3.0;
        NS_ABORT_MSG_IF(access < 0, "RTT must be at least 6 ms");
        PointToPointHelper accessLink;
        accessLink.SetDeviceAttribute("DataRate", StringValue("1Gbps"));
        accessLink.SetChannelAttribute("Delay", TimeValue(MicroSeconds(access * 1000)));
        dS[i] = accessLink.Install(senders.Get(i), routers.Get(0));
        dD[i] = edge.Install(routers.Get(1), receivers.Get(i));
    }

    InternetStackHelper internet;
    internet.Install(senders);
    internet.Install(routers);
    internet.Install(receivers);

    // Bottleneck queue disc (installed before addressing so it is not replaced by the default).
    DataRate bwRate(bw);
    TrafficControlHelper tch;
    if (queueType == "red")
    {
        tch.SetRootQueueDisc("ns3::RedQueueDisc",
                             "MaxSize", QueueSizeValue(QueueSize(QueueSizeUnit::PACKETS, qLimit)),
                             "MinTh", DoubleValue(minTh),
                             "MaxTh", DoubleValue(maxTh),
                             "LInterm", DoubleValue(lInterm),
                             "MeanPktSize", UintegerValue(1500),
                             "LinkBandwidth", DataRateValue(bwRate),
                             "LinkDelay", TimeValue(MilliSeconds(2)),
                             "UseEcn", BooleanValue(ecn));
    }
    else
    {
        tch.SetRootQueueDisc("ns3::FifoQueueDisc",
                             "MaxSize", QueueSizeValue(QueueSize(QueueSizeUnit::PACKETS, qLimit)));
    }
    Ptr<QueueDisc> qd = tch.Install(dBn.Get(0)).Get(0);

    Ipv4AddressHelper ipv4;
    ipv4.SetBase("10.0.0.0", "255.255.255.0");
    ipv4.Assign(dBn);
    std::vector<Ipv4Address> dstAddr(n);
    for (uint32_t i = 0; i < n; ++i)
    {
        std::ostringstream a, b;
        a << "10.1." << i << ".0";
        b << "10.2." << i << ".0";
        ipv4.SetBase(a.str().c_str(), "255.255.255.0");
        ipv4.Assign(dS[i]);
        ipv4.SetBase(b.str().c_str(), "255.255.255.0");
        dstAddr[i] = ipv4.Assign(dD[i]).GetAddress(1);
    }
    Ipv4GlobalRoutingHelper::PopulateRoutingTables();

    // ── Per-node congestion control ──────────────────────────────────────────
    for (uint32_t i = 0; i < n; ++i)
    {
        TypeId tid;
        if (cca[i] == "bbr")
        {
            tid = TcpBbr::GetTypeId();
        }
        else if (cca[i] == "cubic")
        {
            tid = TcpCubic::GetTypeId();
        }
        else
        {
            NS_ABORT_MSG("Unknown cca '" << cca[i] << "' (use bbr or cubic)");
        }
        Config::Set("/NodeList/" + std::to_string(senders.Get(i)->GetId()) +
                        "/$ns3::TcpL4Protocol/SocketType",
                    TypeIdValue(tid));
        if (ecn)
        {
            // DCTCP-style receivers echo ECE exactly for CE-marked packets (accurate
            // ECN feedback, which BBRv2's CE-ratio logic assumes). Receivers send no data.
            Config::Set("/NodeList/" + std::to_string(receivers.Get(i)->GetId()) +
                            "/$ns3::TcpL4Protocol/SocketType",
                        TypeIdValue(TcpDctcp::GetTypeId()));
        }
    }

    // ── Applications ─────────────────────────────────────────────────────────
    uint16_t port = 5000;
    std::vector<Ptr<PacketSink>> sinks(n);
    for (uint32_t i = 0; i < n; ++i)
    {
        PacketSinkHelper sinkHelper("ns3::TcpSocketFactory",
                                    InetSocketAddress(Ipv4Address::GetAny(), port));
        ApplicationContainer sinkApp = sinkHelper.Install(receivers.Get(i));
        sinkApp.Start(Seconds(0.0));
        sinkApp.Stop(Seconds(simTime));
        sinks[i] = DynamicCast<PacketSink>(sinkApp.Get(0));

        BulkSendHelper source("ns3::TcpSocketFactory", InetSocketAddress(dstAddr[i], port));
        source.SetAttribute("MaxBytes", UintegerValue(0));
        ApplicationContainer app = source.Install(senders.Get(i));
        app.Start(Seconds(start[i]));
        app.Stop(Seconds(simTime));
    }

    // ── Traces ───────────────────────────────────────────────────────────────
    AsciiTraceHelper ascii;
    std::vector<uint32_t> retx(n, 0);
    for (uint32_t i = 0; i < n; ++i)
    {
        std::string f = "f" + std::to_string(i);
        std::string sock = "/NodeList/" + std::to_string(senders.Get(i)->GetId()) +
                           "/$ns3::TcpL4Protocol/SocketList/0";
        Time at = Seconds(start[i] + 0.001);
        Simulator::Schedule(at, &Config::ConnectWithoutContext, sock + "/CongestionWindow",
                            MakeBoundCallback(&TraceCwnd, MakeCsv(ascii, "cwnd-" + f + ".csv", "time,cwnd_bytes")));
        Simulator::Schedule(at, &Config::ConnectWithoutContext, sock + "/RTT",
                            MakeBoundCallback(&TraceRtt, MakeCsv(ascii, "rtt-" + f + ".csv", "time,rtt_ms")));
        Simulator::Schedule(at, &Config::ConnectWithoutContext, sock + "/Retransmission",
                            MakeBoundCallback(&TraceRetx, MakeCsv(ascii, "retx-" + f + ".csv", "time,event"),
                                              &retx[i]));
        if (cca[i] == "bbr")
        {
            Simulator::Schedule(at, &Config::ConnectWithoutContext,
                                sock + "/CongestionOps/$ns3::TcpBbr/BbrPhase",
                                MakeBoundCallback(&TracePhase,
                                                  MakeCsv(ascii, "phase-" + f + ".csv",
                                                          "time,state,cycle,inflight_hi")));
        }
    }

    QueueCounters counters;
    QueueCounters lastCounters;
    qd->TraceConnectWithoutContext("Enqueue", MakeBoundCallback(&OnEnqueue, &counters));
    qd->TraceConnectWithoutContext("Drop", MakeBoundCallback(&OnDrop, &counters));
    qd->TraceConnectWithoutContext("Mark", MakeBoundCallback(&OnMark, &counters));
    qd->TraceConnectWithoutContext("Dequeue", MakeBoundCallback(&OnDequeue, &counters));

    std::string gpHeader = "time";
    for (uint32_t i = 0; i < n; ++i)
    {
        gpHeader += ",f" + std::to_string(i);
    }
    gpHeader += ",link";
    std::vector<uint64_t> lastRx(n, 0);
    Simulator::Schedule(Seconds(interval), &SampleGoodput,
                        MakeCsv(ascii, "goodput.csv", gpHeader), &sinks, &lastRx, &counters, interval);
    Simulator::Schedule(Seconds(0.01), &SampleQueue, MakeCsv(ascii, "queue.csv", "time,packets"), qd, 0.01);
    Simulator::Schedule(Seconds(1.0), &SampleDrops,
                        MakeCsv(ascii, "drops.csv", "time,enqueued,dropped,marked"), &counters, &lastCounters);

    double bdpPkts = bwRate.GetBitRate() * (*std::max_element(rtt.begin(), rtt.end()) / 1000.0) / (8 * 1500);
    std::cout << "\n=================================\n"
              << n << " flows, BBR variant=" << variant << ", ccas=" << ccas << "\n"
              << "Bottleneck " << bw << ", queue=" << queueType << " limit=" << qLimit << "p"
              << (queueType == "red" ? " minTh=" + std::to_string(minTh) + " maxTh=" + std::to_string(maxTh) : "")
              << ", ECN=" << (ecn ? "on" : "off") << "\n"
              << "BDP (max RTT) = " << bdpPkts << " packets\n"
              << "=================================\n";

    Simulator::Stop(Seconds(simTime));
    Simulator::Run();

    // ── Summary ──────────────────────────────────────────────────────────────
    std::ofstream sum("summary.csv");
    sum << "flow,cca,rtt_ms,start_s,goodput_mbps,retx\n";
    std::vector<double> gp(n);
    for (uint32_t i = 0; i < n; ++i)
    {
        gp[i] = (sinks[i]->GetTotalRx() * 8.0) / ((simTime - start[i]) * 1e6);
        std::string name = cca[i] == "bbr" ? (variant == "bbrv2" ? "bbrv2" : "bbrv1") : cca[i];
        sum << i << "," << name << "," << rtt[i] << "," << start[i] << "," << gp[i] << "," << retx[i] << "\n";
    }
    double s1 = std::accumulate(gp.begin(), gp.end(), 0.0);
    double s2 = std::inner_product(gp.begin(), gp.end(), gp.begin(), 0.0);
    double jain = (s1 * s1) / (n * s2);
    uint32_t totRetx = std::accumulate(retx.begin(), retx.end(), 0u);
    double lossRate = counters.enq + counters.drops > 0
                          ? 100.0 * counters.drops / (counters.enq + counters.drops)
                          : 0.0;
    std::ofstream tot("totals.csv");
    tot << "enqueued,dropped,marked,loss_pct,retx,jain,bdp_pkts\n"
        << counters.enq << "," << counters.drops << "," << counters.marks << "," << lossRate << ","
        << totRetx << "," << jain << "," << bdpPkts << "\n";

    std::cout << "\n--- Results ---\n";
    for (uint32_t i = 0; i < n; ++i)
    {
        std::cout << "flow " << i << " (" << cca[i] << ", RTT " << rtt[i] << " ms, start " << start[i]
                  << " s): " << gp[i] << " Mbps, " << retx[i] << " retx\n";
    }
    std::cout << "Total goodput:   " << s1 << " Mbps\n"
              << "Jain index:      " << jain << "\n"
              << "Queue: enq=" << counters.enq << " drops=" << counters.drops << " marks=" << counters.marks
              << " loss=" << lossRate << " %\n";

    Simulator::Destroy();
    return 0;
}
