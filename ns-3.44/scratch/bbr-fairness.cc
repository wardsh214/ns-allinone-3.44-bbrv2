// Shared-bottleneck fairness: one BBR flow (v1 or v2) competing with one CUBIC flow.
//
//   s_bbr  ---\                                  /--- d_bbr
//              r0 ==== bottleneck (10Mbps/50ms) ==== r1
//   s_cubic --/                                  \--- d_cubic
//
// Both flows traverse the r0->r1 bottleneck. We log per-flow goodput over time and
// report each flow's average plus Jain's fairness index, to compare how BBRv1 vs
// BBRv2 coexist with CUBIC.
//
//   ./ns3 run "bbr-fairness --bbrVersion=v1 --queueSize=50p"
//   ./ns3 run "bbr-fairness --bbrVersion=v2 --queueSize=50p"

#include "ns3/core-module.h"
#include "ns3/network-module.h"
#include "ns3/internet-module.h"
#include "ns3/point-to-point-module.h"
#include "ns3/applications-module.h"
#include "ns3/traffic-control-module.h"

using namespace ns3;

NS_LOG_COMPONENT_DEFINE("BbrFairness");

// Periodic per-flow goodput sampler.
static void
SampleGoodput(Ptr<OutputStreamWrapper> stream,
              Ptr<PacketSink> sink,
              uint64_t& lastRx,
              double interval)
{
    uint64_t cur = sink->GetTotalRx();
    double tpMbps = ((cur - lastRx) * 8.0) / (interval * 1e6);
    lastRx = cur;
    *stream->GetStream() << Simulator::Now().GetSeconds() << "," << tpMbps << "\n";
    Simulator::Schedule(Seconds(interval), &SampleGoodput, stream, sink, std::ref(lastRx), interval);
}

int main(int argc, char* argv[])
{
    std::string bbrVersion = "v1";    // v1 or v2
    std::string queueSize  = "50p";
    double      simTime    = 60.0;
    CommandLine cmd;
    cmd.AddValue("bbrVersion", "BBR flavour competing with CUBIC: v1 or v2", bbrVersion);
    cmd.AddValue("queueSize", "Bottleneck DropTail queue size (e.g. 50p)", queueSize);
    cmd.AddValue("simTime", "Simulation duration in seconds", simTime);
    cmd.Parse(argc, argv);

    std::string bbrVariant = (bbrVersion == "v2") ? "BBR V2" : "BBR";

    // ── Socket defaults (shared by both flows) ───────────────────────────────
    Config::SetDefault("ns3::TcpSocket::SndBufSize", UintegerValue(4 * 1024 * 1024));
    Config::SetDefault("ns3::TcpSocket::RcvBufSize", UintegerValue(4 * 1024 * 1024));
    Config::SetDefault("ns3::TcpSocket::SegmentSize", UintegerValue(1448));
    // Selects which BBR flavour the BBR node uses (harmless for the CUBIC node).
    Config::SetDefault("ns3::TcpBbr::BBRVariant", StringValue(bbrVariant));

    // ── Topology: 2 senders -> r0 == r1 -> 2 receivers ───────────────────────
    NodeContainer senders;   senders.Create(2);   // 0 = BBR, 1 = CUBIC
    NodeContainer routers;   routers.Create(2);   // 0 = r0,  1 = r1
    NodeContainer receivers; receivers.Create(2); // 0 = BBR, 1 = CUBIC

    Ptr<Node> sBbr = senders.Get(0),   sCubic = senders.Get(1);
    Ptr<Node> r0   = routers.Get(0),   r1     = routers.Get(1);
    Ptr<Node> dBbr = receivers.Get(0), dCubic = receivers.Get(1);

    PointToPointHelper edge;
    edge.SetDeviceAttribute("DataRate", StringValue("1Gbps"));
    edge.SetChannelAttribute("Delay",   StringValue("1ms"));

    PointToPointHelper bottleneck;
    bottleneck.SetDeviceAttribute("DataRate", StringValue("10Mbps"));
    bottleneck.SetChannelAttribute("Delay",   StringValue("50ms"));
    bottleneck.SetQueue("ns3::DropTailQueue<Packet>",
                        "MaxSize", QueueSizeValue(QueueSize(queueSize)));

    NetDeviceContainer dSBbr   = edge.Install(sBbr, r0);
    NetDeviceContainer dSCubic = edge.Install(sCubic, r0);
    NetDeviceContainer dBn     = bottleneck.Install(r0, r1);
    NetDeviceContainer dDBbr   = edge.Install(r1, dBbr);
    NetDeviceContainer dDCubic = edge.Install(r1, dCubic);

    InternetStackHelper internet;
    internet.Install(senders);
    internet.Install(routers);
    internet.Install(receivers);

    // ── Per-node congestion control: BBR node vs CUBIC node ──────────────────
    Config::Set("/NodeList/" + std::to_string(sBbr->GetId()) +
                    "/$ns3::TcpL4Protocol/SocketType",
                TypeIdValue(TcpBbr::GetTypeId()));
    Config::Set("/NodeList/" + std::to_string(sCubic->GetId()) +
                    "/$ns3::TcpL4Protocol/SocketType",
                TypeIdValue(TcpCubic::GetTypeId()));

    // ── Addressing ───────────────────────────────────────────────────────────
    Ipv4AddressHelper ipv4;
    ipv4.SetBase("10.0.1.0", "255.255.255.0"); ipv4.Assign(dSBbr);
    ipv4.SetBase("10.0.2.0", "255.255.255.0"); ipv4.Assign(dSCubic);
    ipv4.SetBase("10.0.3.0", "255.255.255.0"); ipv4.Assign(dBn);
    // ns-3 installs its default queue disc (FqCoDel) on every device when addresses are
    // assigned. Remove it from the bottleneck, so that the DropTail device queue configured
    // above is the only buffer: a plain tail-drop bottleneck of exactly queueSize.
    TrafficControlHelper tch;
    tch.Uninstall(dBn);
    ipv4.SetBase("10.0.4.0", "255.255.255.0");
    Ipv4InterfaceContainer iDBbr = ipv4.Assign(dDBbr);
    ipv4.SetBase("10.0.5.0", "255.255.255.0");
    Ipv4InterfaceContainer iDCubic = ipv4.Assign(dDCubic);
    Ipv4GlobalRoutingHelper::PopulateRoutingTables();

    // ── Applications: a bulk sender per flow into its own sink ───────────────
    uint16_t port = 5000;

    PacketSinkHelper sinkHelper("ns3::TcpSocketFactory",
                                InetSocketAddress(Ipv4Address::GetAny(), port));
    ApplicationContainer sinkBbr   = sinkHelper.Install(dBbr);
    ApplicationContainer sinkCubic = sinkHelper.Install(dCubic);
    sinkBbr.Start(Seconds(0.0));   sinkBbr.Stop(Seconds(simTime));
    sinkCubic.Start(Seconds(0.0)); sinkCubic.Stop(Seconds(simTime));

    BulkSendHelper srcBbr("ns3::TcpSocketFactory",
                          InetSocketAddress(iDBbr.GetAddress(1), port));
    srcBbr.SetAttribute("MaxBytes", UintegerValue(0));
    ApplicationContainer appBbr = srcBbr.Install(sBbr);
    appBbr.Start(Seconds(1.0)); appBbr.Stop(Seconds(simTime));

    BulkSendHelper srcCubic("ns3::TcpSocketFactory",
                            InetSocketAddress(iDCubic.GetAddress(1), port));
    srcCubic.SetAttribute("MaxBytes", UintegerValue(0));
    ApplicationContainer appCubic = srcCubic.Install(sCubic);
    appCubic.Start(Seconds(1.0)); appCubic.Stop(Seconds(simTime));

    // ── Per-flow goodput CSVs ────────────────────────────────────────────────
    AsciiTraceHelper ascii;
    auto sBbrCsv   = ascii.CreateFileStream("goodput-bbr-"   + bbrVersion + ".csv");
    auto sCubicCsv = ascii.CreateFileStream("goodput-cubic-" + bbrVersion + ".csv");
    *sBbrCsv->GetStream()   << "time,goodput_mbps\n";
    *sCubicCsv->GetStream() << "time,goodput_mbps\n";

    Ptr<PacketSink> pBbr   = DynamicCast<PacketSink>(sinkBbr.Get(0));
    Ptr<PacketSink> pCubic = DynamicCast<PacketSink>(sinkCubic.Get(0));
    static uint64_t lastBbr = 0, lastCubic = 0;
    lastBbr = 0; lastCubic = 0;
    Simulator::Schedule(Seconds(2.0), &SampleGoodput, sBbrCsv,   pBbr,   std::ref(lastBbr),   0.5);
    Simulator::Schedule(Seconds(2.0), &SampleGoodput, sCubicCsv, pCubic, std::ref(lastCubic), 0.5);

    std::cout << "\n=================================\n"
              << "Fairness run: BBR" << bbrVersion << " vs CUBIC\n"
              << "Bottleneck: 10 Mbps / 50 ms, queue=" << queueSize << "\n"
              << "=================================\n";

    Simulator::Stop(Seconds(simTime));
    Simulator::Run();

    // ── Final goodput + Jain's fairness index ────────────────────────────────
    double span = simTime - 1.0; // flows start at t=1s
    double tpBbr   = (pBbr->GetTotalRx()   * 8.0) / (span * 1e6);
    double tpCubic = (pCubic->GetTotalRx() * 8.0) / (span * 1e6);
    double sum  = tpBbr + tpCubic;
    double sum2 = tpBbr * tpBbr + tpCubic * tpCubic;
    double jain = (sum * sum) / (2.0 * sum2); // n=2 -> range [0.5, 1.0]

    std::cout << "\n--- Results (BBR" << bbrVersion << " vs CUBIC) ---\n"
              << "BBR" << bbrVersion << "  goodput: " << tpBbr   << " Mbps\n"
              << "CUBIC      goodput: " << tpCubic << " Mbps\n"
              << "Link utilisation:   " << sum << " / 10 Mbps\n"
              << "BBR share:          " << (100.0 * tpBbr / sum) << " %\n"
              << "Jain fairness idx:  " << jain << "  (0.5=unfair, 1.0=perfect)\n";

    Simulator::Destroy();
    return 0;
}
