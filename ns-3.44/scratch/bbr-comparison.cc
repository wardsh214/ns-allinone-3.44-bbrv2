// One flow over a bottleneck: BBRv1, BBRv2 or CUBIC.
//
//   sender --(1 Gbps, 1 ms)-- router ==== bottleneck (10 Mbps, 50 ms) ==== receiver
//                                    [drop-tail queue of queueSize packets]
//
// Base RTT 104 ms, BDP about 85 packets. Writes CSVs to the current directory:
// cwnd, RTT, last RTT, bytes in flight, pacing rate, ssthresh, RTO, rwnd, retransmissions,
// throughput (every tpInterval s) and, for BBR, phase-<variant>.csv (state, ProbeBW phase,
// inflight_hi).
//
//   ./ns3 run "bbr-comparison --tcpVariant=bbrv2 --queueSize=20p"
//   ./ns3 run "bbr-comparison --tcpVariant=bbr --queueSize=200p --tpInterval=0.05"

#include "ns3/core-module.h"
#include "ns3/network-module.h"
#include "ns3/internet-module.h"
#include "ns3/point-to-point-module.h"
#include "ns3/applications-module.h"
#include "ns3/traffic-control-module.h"
#include "ns3/tcp-header.h"

using namespace ns3;

// ── Generic callbacks ────────────────────────────────────────────────────────

static void
TraceUint32(Ptr<OutputStreamWrapper> stream, uint32_t, uint32_t newVal)
{
    *stream->GetStream() << Simulator::Now().GetSeconds() << "," << newVal << "\n";
}

static void
TraceTime(Ptr<OutputStreamWrapper> stream, Time, Time newVal)
{
    *stream->GetStream() << Simulator::Now().GetSeconds() << "," << newVal.GetMilliSeconds() << "\n";
}

static void
TraceDataRate(Ptr<OutputStreamWrapper> stream, DataRate, DataRate newVal)
{
    *stream->GetStream() << Simulator::Now().GetSeconds() << ","
                         << newVal.GetBitRate() / 1e6 << "\n";
}

static void
TraceRetransmission(Ptr<OutputStreamWrapper> stream,
                    const Ptr<const Packet>,
                    const TcpHeader&,
                    const Address&,
                    const Address&,
                    const Ptr<const TcpSocketBase>)
{
    *stream->GetStream() << Simulator::Now().GetSeconds() << ",1\n";
}

static void
TracePhase(Ptr<OutputStreamWrapper> stream, uint32_t state, uint32_t cycle, uint32_t inflightHi)
{
    *stream->GetStream() << Simulator::Now().GetSeconds() << "," << state << "," << cycle << ","
                         << inflightHi << "\n";
}

// ── Per-second throughput ────────────────────────────────────────────────────

static void
RecordThroughput(Ptr<OutputStreamWrapper> stream,
                 Ptr<PacketSink> sink,
                 uint64_t& lastRx,
                 double interval)
{
    uint64_t cur = sink->GetTotalRx();
    double tpMbps = ((cur - lastRx) * 8.0) / (interval * 1e6);
    lastRx = cur;
    *stream->GetStream() << Simulator::Now().GetSeconds() << "," << tpMbps << "\n";
    Simulator::Schedule(Seconds(interval), &RecordThroughput, stream, sink, std::ref(lastRx), interval);
}

// ── Helper: open a CSV and write a header line ───────────────────────────────

static Ptr<OutputStreamWrapper>
MakeCsv(AsciiTraceHelper& ascii, const std::string& name, const std::string& header)
{
    auto s = ascii.CreateFileStream(name);
    *s->GetStream() << header << "\n";
    return s;
}

// ────────────────────────────────────────────────────────────────────────────
NS_LOG_COMPONENT_DEFINE("BbrComparison");

int main(int argc, char* argv[])
{
    std::string tcpVariant = "bbr";
    std::string queueSize  = "100p";
    double      tpInterval = 1.0;
    CommandLine cmd;
    cmd.AddValue("tcpVariant", "TCP variant: bbr (BBRv1), bbrv2 (BBRv2) or cubic", tcpVariant);
    cmd.AddValue("queueSize", "Bottleneck DropTail queue size (e.g. 100p or 64000B)", queueSize);
    cmd.AddValue("tpInterval", "Throughput sampling interval in seconds", tpInterval);
    cmd.Parse(argc, argv);

    // ── Socket defaults ──────────────────────────────────────────────────────
    Config::SetDefault("ns3::TcpSocket::SndBufSize", UintegerValue(4 * 1024 * 1024));
    Config::SetDefault("ns3::TcpSocket::RcvBufSize", UintegerValue(4 * 1024 * 1024));
    Config::SetDefault("ns3::TcpSocket::SegmentSize", UintegerValue(1448));

    if (tcpVariant == "bbr")
    {
        // BBRv1: the merged TcpBbr class defaults its BBRVariant attribute to "BBR".
        Config::SetDefault("ns3::TcpL4Protocol::SocketType", TypeIdValue(TcpBbr::GetTypeId()));
        Config::SetDefault("ns3::TcpBbr::BBRVariant", StringValue("BBR"));
    }
    else if (tcpVariant == "bbrv2")
    {
        // BBRv2: same class, switched to the v2 logic via the BBRVariant attribute.
        Config::SetDefault("ns3::TcpL4Protocol::SocketType", TypeIdValue(TcpBbr::GetTypeId()));
        Config::SetDefault("ns3::TcpBbr::BBRVariant", StringValue("BBR V2"));
    }
    else if (tcpVariant == "cubic")
        Config::SetDefault("ns3::TcpL4Protocol::SocketType", TypeIdValue(TcpCubic::GetTypeId()));
    else
    {
        std::cerr << "Unknown tcpVariant: " << tcpVariant
                  << " (use 'bbr', 'bbrv2' or 'cubic')\n";
        return 1;
    }

    // ── Topology ─────────────────────────────────────────────────────────────
    NodeContainer nodes;
    nodes.Create(3);
    Ptr<Node> sender   = nodes.Get(0);
    Ptr<Node> router   = nodes.Get(1);
    Ptr<Node> receiver = nodes.Get(2);

    PointToPointHelper fastLink;
    fastLink.SetDeviceAttribute("DataRate", StringValue("1Gbps"));
    fastLink.SetChannelAttribute("Delay",   StringValue("1ms"));

    PointToPointHelper bottleneckLink;
    bottleneckLink.SetDeviceAttribute("DataRate", StringValue("10Mbps"));
    bottleneckLink.SetChannelAttribute("Delay",   StringValue("50ms"));
    // Bound the bottleneck queue so the link actually drops when BBR overshoots.
    // BBRv2 uses these losses to cap inflight_hi; BBRv1 largely ignores them.
    bottleneckLink.SetQueue("ns3::DropTailQueue<Packet>",
                            "MaxSize", QueueSizeValue(QueueSize(queueSize)));

    NetDeviceContainer d1 = fastLink.Install(sender, router);
    NetDeviceContainer d2 = bottleneckLink.Install(router, receiver);

    InternetStackHelper internet;
    internet.Install(nodes);

    Ipv4AddressHelper ipv4;
    ipv4.SetBase("10.1.1.0", "255.255.255.0");
    Ipv4InterfaceContainer i1 = ipv4.Assign(d1);
    ipv4.SetBase("10.1.2.0", "255.255.255.0");
    Ipv4InterfaceContainer i2 = ipv4.Assign(d2);
    // ns-3 installs its default queue disc (FqCoDel) on every device when addresses are
    // assigned. Remove it from the bottleneck, so that the DropTail device queue configured
    // above is the only buffer: a plain tail-drop bottleneck of exactly queueSize.
    TrafficControlHelper tch;
    tch.Uninstall(d2);
    Ipv4GlobalRoutingHelper::PopulateRoutingTables();

    // ── Applications ─────────────────────────────────────────────────────────
    uint16_t port = 5000;
    PacketSinkHelper sinkHelper("ns3::TcpSocketFactory",
                                InetSocketAddress(Ipv4Address::GetAny(), port));
    ApplicationContainer sinkApp = sinkHelper.Install(receiver);
    sinkApp.Start(Seconds(0.0));
    sinkApp.Stop(Seconds(60.0));

    BulkSendHelper source("ns3::TcpSocketFactory",
                          InetSocketAddress(i2.GetAddress(1), port));
    source.SetAttribute("MaxBytes", UintegerValue(0));
    ApplicationContainer sourceApp = source.Install(sender);
    sourceApp.Start(Seconds(1.0));
    sourceApp.Stop(Seconds(60.0));

    // ── CSV streams ──────────────────────────────────────────────────────────
    AsciiTraceHelper ascii;
    std::string v = tcpVariant;

    auto sCwnd    = MakeCsv(ascii, "cwnd-"          + v + ".csv", "time,cwnd_bytes");
    auto sRtt     = MakeCsv(ascii, "rtt-"           + v + ".csv", "time,rtt_ms");
    auto sLastRtt = MakeCsv(ascii, "last-rtt-"      + v + ".csv", "time,last_rtt_ms");
    auto sFlight  = MakeCsv(ascii, "bytes-flight-"  + v + ".csv", "time,bytes_in_flight");
    auto sPacing  = MakeCsv(ascii, "pacing-rate-"   + v + ".csv", "time,pacing_rate_mbps");
    auto sSst     = MakeCsv(ascii, "ssthresh-"      + v + ".csv", "time,ssthresh_bytes");
    auto sRto     = MakeCsv(ascii, "rto-"           + v + ".csv", "time,rto_ms");
    auto sRwnd    = MakeCsv(ascii, "rwnd-"          + v + ".csv", "time,rwnd_bytes");
    auto sRetx    = MakeCsv(ascii, "retransmissions-" + v + ".csv", "time,event");
    auto sTp      = MakeCsv(ascii, "throughput-"    + v + ".csv", "time,throughput_mbps");


    // ── Connect traces after socket is created ────────────────────────────────
    std::string sock = "/NodeList/0/$ns3::TcpL4Protocol/SocketList/*";

    Simulator::Schedule(Seconds(1.001), &Config::ConnectWithoutContext,
        sock + "/CongestionWindow",
        MakeBoundCallback(&TraceUint32, sCwnd));

    Simulator::Schedule(Seconds(1.001), &Config::ConnectWithoutContext,
        sock + "/RTT",
        MakeBoundCallback(&TraceTime, sRtt));

    Simulator::Schedule(Seconds(1.001), &Config::ConnectWithoutContext,
        sock + "/LastRTT",
        MakeBoundCallback(&TraceTime, sLastRtt));

    Simulator::Schedule(Seconds(1.001), &Config::ConnectWithoutContext,
        sock + "/BytesInFlight",
        MakeBoundCallback(&TraceUint32, sFlight));

    Simulator::Schedule(Seconds(1.001), &Config::ConnectWithoutContext,
        sock + "/PacingRate",
        MakeBoundCallback(&TraceDataRate, sPacing));

    Simulator::Schedule(Seconds(1.001), &Config::ConnectWithoutContext,
        sock + "/SlowStartThreshold",
        MakeBoundCallback(&TraceUint32, sSst));

    Simulator::Schedule(Seconds(1.001), &Config::ConnectWithoutContext,
        sock + "/RTO",
        MakeBoundCallback(&TraceTime, sRto));

    Simulator::Schedule(Seconds(1.001), &Config::ConnectWithoutContext,
        sock + "/RWND",
        MakeBoundCallback(&TraceUint32, sRwnd));

    Simulator::Schedule(Seconds(1.001), &Config::ConnectWithoutContext,
        sock + "/Retransmission",
        MakeBoundCallback(&TraceRetransmission, sRetx));

    if (tcpVariant != "cubic")
    {
        Simulator::Schedule(Seconds(1.001), &Config::ConnectWithoutContext,
            sock + "/CongestionOps/$ns3::TcpBbr/BbrPhase",
            MakeBoundCallback(&TracePhase,
                              MakeCsv(ascii, "phase-" + v + ".csv", "time,state,cycle,inflight_hi")));
    }

    // Per-second throughput
    Ptr<PacketSink> sinkPtr = DynamicCast<PacketSink>(sinkApp.Get(0));
    static uint64_t lastRx = 0;
    lastRx = 0;
    Simulator::Schedule(Seconds(2.0), &RecordThroughput, sTp, sinkPtr, std::ref(lastRx), tpInterval);

    // ── Run ──────────────────────────────────────────────────────────────────
    std::cout << "\n"
              << "=================================\n"
              << "Running " << tcpVariant << " simulation\n"
              << "Topology: Sender -> Router -> Receiver\n"
              << "Bottleneck: 10 Mbps / 50 ms\n"
              << "=================================\n";

    Simulator::Stop(Seconds(60.0));
    Simulator::Run();

    double throughputMbps = (sinkPtr->GetTotalRx() * 8.0) / (59.0 * 1e6);
    std::cout << "\n"
              << "Total received bytes: " << sinkPtr->GetTotalRx() << "\n"
              << "Average throughput:   " << throughputMbps << " Mbps\n";

    Simulator::Destroy();
    return 0;
}
