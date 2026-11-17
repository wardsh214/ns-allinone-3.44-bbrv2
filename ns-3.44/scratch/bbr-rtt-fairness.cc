// RTT fairness: two flows of the SAME congestion control with different RTTs.
//
//   s_short (2ms)  ---\                                  /--- d_short
//                      r0 ==== bottleneck (10Mbps/2ms) ==== r1
//   s_long  (47ms) ---/                                  \--- d_long
//
// Base RTTs: short flow ~10 ms, long flow ~100 ms. We log per-flow goodput over
// time and report each flow's average plus Jain's fairness index.
//
//   ./ns3 run "bbr-rtt-fairness --tcpVariant=bbr   --queueSize=200p"
//   ./ns3 run "bbr-rtt-fairness --tcpVariant=bbrv2 --queueSize=200p"

#include "ns3/core-module.h"
#include "ns3/network-module.h"
#include "ns3/internet-module.h"
#include "ns3/point-to-point-module.h"
#include "ns3/applications-module.h"
#include "ns3/traffic-control-module.h"

using namespace ns3;

NS_LOG_COMPONENT_DEFINE("BbrRttFairness");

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
    std::string tcpVariant = "bbr";   // bbr (BBRv1), bbrv2 or cubic
    std::string queueSize  = "200p";
    std::string shortDelay = "2ms";   // sender access delay of the short-RTT flow
    std::string longDelay  = "47ms";  // sender access delay of the long-RTT flow
    double      simTime    = 60.0;
    CommandLine cmd;
    cmd.AddValue("tcpVariant", "Congestion control of both flows: bbr, bbrv2 or cubic", tcpVariant);
    cmd.AddValue("queueSize", "Bottleneck DropTail queue size (e.g. 200p)", queueSize);
    cmd.AddValue("shortDelay", "Access-link delay of the short-RTT sender", shortDelay);
    cmd.AddValue("longDelay", "Access-link delay of the long-RTT sender", longDelay);
    cmd.AddValue("simTime", "Simulation duration in seconds", simTime);
    cmd.Parse(argc, argv);

    // ── Socket defaults (shared by both flows) ───────────────────────────────
    Config::SetDefault("ns3::TcpSocket::SndBufSize", UintegerValue(8 * 1024 * 1024));
    Config::SetDefault("ns3::TcpSocket::RcvBufSize", UintegerValue(8 * 1024 * 1024));
    Config::SetDefault("ns3::TcpSocket::SegmentSize", UintegerValue(1448));

    if (tcpVariant == "bbr" || tcpVariant == "bbrv2")
    {
        Config::SetDefault("ns3::TcpL4Protocol::SocketType", TypeIdValue(TcpBbr::GetTypeId()));
        Config::SetDefault("ns3::TcpBbr::BBRVariant",
                           StringValue(tcpVariant == "bbrv2" ? "BBR V2" : "BBR"));
    }
    else if (tcpVariant == "cubic")
        Config::SetDefault("ns3::TcpL4Protocol::SocketType", TypeIdValue(TcpCubic::GetTypeId()));
    else
    {
        std::cerr << "Unknown tcpVariant: " << tcpVariant
                  << " (use 'bbr', 'bbrv2' or 'cubic')\n";
        return 1;
    }

    // ── Topology: 2 senders -> r0 == r1 -> 2 receivers ───────────────────────
    NodeContainer senders;   senders.Create(2);   // 0 = short RTT, 1 = long RTT
    NodeContainer routers;   routers.Create(2);   // 0 = r0,  1 = r1
    NodeContainer receivers; receivers.Create(2);

    PointToPointHelper shortAccess;
    shortAccess.SetDeviceAttribute("DataRate", StringValue("1Gbps"));
    shortAccess.SetChannelAttribute("Delay",   StringValue(shortDelay));

    PointToPointHelper longAccess;
    longAccess.SetDeviceAttribute("DataRate", StringValue("1Gbps"));
    longAccess.SetChannelAttribute("Delay",   StringValue(longDelay));

    PointToPointHelper edge;
    edge.SetDeviceAttribute("DataRate", StringValue("1Gbps"));
    edge.SetChannelAttribute("Delay",   StringValue("1ms"));

    PointToPointHelper bottleneck;
    bottleneck.SetDeviceAttribute("DataRate", StringValue("10Mbps"));
    bottleneck.SetChannelAttribute("Delay",   StringValue("2ms"));
    bottleneck.SetQueue("ns3::DropTailQueue<Packet>",
                        "MaxSize", QueueSizeValue(QueueSize(queueSize)));

    NetDeviceContainer dSShort = shortAccess.Install(senders.Get(0), routers.Get(0));
    NetDeviceContainer dSLong  = longAccess.Install(senders.Get(1), routers.Get(0));
    NetDeviceContainer dBn     = bottleneck.Install(routers.Get(0), routers.Get(1));
    NetDeviceContainer dDShort = edge.Install(routers.Get(1), receivers.Get(0));
    NetDeviceContainer dDLong  = edge.Install(routers.Get(1), receivers.Get(1));

    InternetStackHelper internet;
    internet.Install(senders);
    internet.Install(routers);
    internet.Install(receivers);

    // ── Addressing ───────────────────────────────────────────────────────────
    Ipv4AddressHelper ipv4;
    ipv4.SetBase("10.0.1.0", "255.255.255.0"); ipv4.Assign(dSShort);
    ipv4.SetBase("10.0.2.0", "255.255.255.0"); ipv4.Assign(dSLong);
    ipv4.SetBase("10.0.3.0", "255.255.255.0"); ipv4.Assign(dBn);
    // ns-3 installs its default queue disc (FqCoDel) on every device when addresses are
    // assigned. Remove it from the bottleneck, so that the DropTail device queue configured
    // above is the only buffer: a plain tail-drop bottleneck of exactly queueSize.
    TrafficControlHelper tch;
    tch.Uninstall(dBn);
    ipv4.SetBase("10.0.4.0", "255.255.255.0");
    Ipv4InterfaceContainer iDShort = ipv4.Assign(dDShort);
    ipv4.SetBase("10.0.5.0", "255.255.255.0");
    Ipv4InterfaceContainer iDLong = ipv4.Assign(dDLong);
    Ipv4GlobalRoutingHelper::PopulateRoutingTables();

    // ── Applications: a bulk sender per flow into its own sink ───────────────
    uint16_t port = 5000;

    PacketSinkHelper sinkHelper("ns3::TcpSocketFactory",
                                InetSocketAddress(Ipv4Address::GetAny(), port));
    ApplicationContainer sinkShort = sinkHelper.Install(receivers.Get(0));
    ApplicationContainer sinkLong  = sinkHelper.Install(receivers.Get(1));
    sinkShort.Start(Seconds(0.0)); sinkShort.Stop(Seconds(simTime));
    sinkLong.Start(Seconds(0.0));  sinkLong.Stop(Seconds(simTime));

    BulkSendHelper srcShort("ns3::TcpSocketFactory",
                            InetSocketAddress(iDShort.GetAddress(1), port));
    srcShort.SetAttribute("MaxBytes", UintegerValue(0));
    ApplicationContainer appShort = srcShort.Install(senders.Get(0));
    appShort.Start(Seconds(1.0)); appShort.Stop(Seconds(simTime));

    BulkSendHelper srcLong("ns3::TcpSocketFactory",
                           InetSocketAddress(iDLong.GetAddress(1), port));
    srcLong.SetAttribute("MaxBytes", UintegerValue(0));
    ApplicationContainer appLong = srcLong.Install(senders.Get(1));
    appLong.Start(Seconds(1.0)); appLong.Stop(Seconds(simTime));

    // ── Per-flow goodput CSVs ────────────────────────────────────────────────
    AsciiTraceHelper ascii;
    auto sShortCsv = ascii.CreateFileStream("goodput-short-" + tcpVariant + ".csv");
    auto sLongCsv  = ascii.CreateFileStream("goodput-long-"  + tcpVariant + ".csv");
    *sShortCsv->GetStream() << "time,goodput_mbps\n";
    *sLongCsv->GetStream()  << "time,goodput_mbps\n";

    Ptr<PacketSink> pShort = DynamicCast<PacketSink>(sinkShort.Get(0));
    Ptr<PacketSink> pLong  = DynamicCast<PacketSink>(sinkLong.Get(0));
    static uint64_t lastShort = 0, lastLong = 0;
    lastShort = 0; lastLong = 0;
    Simulator::Schedule(Seconds(2.0), &SampleGoodput, sShortCsv, pShort, std::ref(lastShort), 0.5);
    Simulator::Schedule(Seconds(2.0), &SampleGoodput, sLongCsv,  pLong,  std::ref(lastLong),  0.5);

    std::cout << "\n=================================\n"
              << "RTT fairness run: " << tcpVariant << " (short RTT) vs "
              << tcpVariant << " (long RTT)\n"
              << "Bottleneck: 10 Mbps / 2 ms, queue=" << queueSize << "\n"
              << "=================================\n";

    Simulator::Stop(Seconds(simTime));
    Simulator::Run();

    // ── Final goodput + Jain's fairness index ────────────────────────────────
    double span = simTime - 1.0; // flows start at t=1s
    double tpShort = (pShort->GetTotalRx() * 8.0) / (span * 1e6);
    double tpLong  = (pLong->GetTotalRx()  * 8.0) / (span * 1e6);
    double sum  = tpShort + tpLong;
    double sum2 = tpShort * tpShort + tpLong * tpLong;
    double jain = (sum * sum) / (2.0 * sum2); // n=2 -> range [0.5, 1.0]

    std::cout << "\n--- Results (" << tcpVariant << ") ---\n"
              << "Short-RTT goodput: " << tpShort << " Mbps\n"
              << "Long-RTT  goodput: " << tpLong  << " Mbps\n"
              << "Link utilisation:  " << sum << " / 10 Mbps\n"
              << "Long-RTT share:    " << (100.0 * tpLong / sum) << " %\n"
              << "Jain fairness idx: " << jain << "  (0.5=unfair, 1.0=perfect)\n";

    Simulator::Destroy();
    return 0;
}
