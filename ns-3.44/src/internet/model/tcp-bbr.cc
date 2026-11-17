/* -*- Mode:C++; c-file-style:"gnu"; indent-tabs-mode:nil; -*- */
/*
 * Copyright (c) 2018 NITK Surathkal
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation;
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA
 *
 * Authors: Vivek Jain <jain.vivek.anand@gmail.com>
 *          Viyom Mittal <viyommittal@gmail.com>
 *          Mohit P. Tahiliani <tahiliani@nitk.edu.in>
 */

#include "tcp-bbr.h"
#include "ns3/log.h"
#include "ns3/tcp-socket-base.h"

namespace ns3 {

NS_LOG_COMPONENT_DEFINE ("TcpBbr");
NS_OBJECT_ENSURE_REGISTERED (TcpBbr);

const double TcpBbr::PACING_GAIN_CYCLE [] = {5.0 / 4, 3.0 / 4, 1, 1, 1, 1, 1, 1};
const double TcpBbr::PACING_GAIN_CYCLE_HSR [] = {3.0 / 2, 0.5, 3.0 /2, 0.5, 3.0 / 2, 0.5, 3.0 / 2, 0.5};
const double TcpBbr::PACING_GAIN_CYCLE_DELAY [] = {1.11, 0.9, 1, 1, 1, 1, 1, 1};

TypeId
TcpBbr::GetTypeId (void)
{
  static TypeId tid = TypeId ("ns3::TcpBbr")
    .SetParent<TcpCongestionOps> ()
    .AddConstructor<TcpBbr> ()
    .SetGroupName ("Internet")
    .AddAttribute ("HighGain",
                   "Value of high gain",
                   DoubleValue (2.89),
                   MakeDoubleAccessor (&TcpBbr::m_highGain),
                   MakeDoubleChecker<double> ())
    .AddAttribute ("BwWindowLength",
                   "Length of bandwidth windowed filter",
                   UintegerValue (10),
                   MakeUintegerAccessor (&TcpBbr::m_bandwidthWindowLength),
                   MakeUintegerChecker<uint32_t> ())
    .AddAttribute ("RttWindowLength",
                   "Length of bandwidth windowed filter",
                   TimeValue (Seconds (10)),
                   MakeTimeAccessor (&TcpBbr::m_rtPropFilterLen),
                   MakeTimeChecker ())
    .AddAttribute ("ProbeRttDuration",
                   "Length of bandwidth windowed filter",
                   TimeValue (MilliSeconds (200)),
                   MakeTimeAccessor (&TcpBbr::m_probeRttDuration),
                   MakeTimeChecker ())
    .AddAttribute ("BBRVariant",
                   "Variant of BBR to use",
                   EnumValue (TcpBbr::BBR),
                   MakeEnumAccessor<BbrVar> (&TcpBbr::m_variant),
                   MakeEnumChecker (BbrVar::BBR, "BBR",
                                    BbrVar::BBR_PRIME, "BBR Prime",
                                    BbrVar::BBR_PLUS, "BBR Plus",
                                    BbrVar::BBR_HSR, "BBR+",
                                    BbrVar::BBR_DELAY, "Delay-BBR",
                                    BbrVar::BBR_V2, "BBR V2"))
    .AddAttribute ("RTPropLambda",
                   "Value of lambda to use for BBR+ RtProp estimation",
                   DoubleValue (1.0/8.0),
                   MakeDoubleAccessor (&TcpBbr::m_lambda),
                   MakeDoubleChecker<double> ())
    .AddAttribute ("EnableEcn",
                   "Whether to use Ecn or not",
                   BooleanValue (false),
                   MakeBooleanAccessor (&TcpBbr::m_enableEcn),
                   MakeBooleanChecker ())
    .AddAttribute ("EnableExp",
                   "Whether to use experimental changes or not",
                   BooleanValue (false),
                   MakeBooleanAccessor (&TcpBbr::m_enableExp),
                   MakeBooleanChecker ())
    .AddTraceSource ("BbrPhase",
                     "BBR state or ProbeBW phase changed: (state, cycle index, inflight_hi bytes)",
                     MakeTraceSourceAccessor (&TcpBbr::m_phaseTrace),
                     "ns3::TracedValueCallback::Uint32")
  ;
  return tid;
}

TcpBbr::TcpBbr ()
  : TcpCongestionOps ()
{
  NS_LOG_FUNCTION (this);
  m_uv = CreateObject<UniformRandomVariable> ();
}

TcpBbr::TcpBbr (const TcpBbr &sock)
  : TcpCongestionOps (sock),
    m_bandwidthWindowLength (sock.m_bandwidthWindowLength),
    m_pacingGain (sock.m_pacingGain),
    m_cWndGain (sock.m_cWndGain),
    m_highGain (sock.m_highGain),
    m_isPipeFilled (sock.m_isPipeFilled),
    m_minPipeCwnd (sock.m_minPipeCwnd),
    m_roundCount (sock.m_roundCount),
    m_roundStart (sock.m_roundStart),
    m_nextRoundDelivered (sock.m_nextRoundDelivered),
    m_probeRttDuration (sock.m_probeRttDuration),
    m_probeRtPropStamp (sock.m_probeRtPropStamp),
    m_probeRttDoneStamp (sock.m_probeRttDoneStamp),
    m_probeRttRoundDone (sock.m_probeRttRoundDone),
    m_packetConservation (sock.m_packetConservation),
    m_priorCwnd (sock.m_priorCwnd),
    m_idleRestart (sock.m_idleRestart),
    m_targetCWnd (sock.m_targetCWnd),
    m_fullBandwidth (sock.m_fullBandwidth),
    m_fullBandwidthCount (sock.m_fullBandwidthCount),
    m_rtProp (Time::Max ()),
    m_sendQuantum (sock.m_sendQuantum),
    m_cycleStamp (sock.m_cycleStamp),
    m_cycleIndex (sock.m_cycleIndex),
    m_rtPropExpired (sock.m_rtPropExpired),
    m_rtPropFilterLen (sock.m_rtPropFilterLen),
    m_rtPropStamp (sock.m_rtPropStamp),
    m_isInitialized (sock.m_isInitialized)
{
  NS_LOG_FUNCTION (this);
  m_uv = CreateObject<UniformRandomVariable> ();
}

int64_t
TcpBbr::AssignStreams (int64_t stream)
{
  NS_LOG_FUNCTION (this << stream);
  m_uv->SetStream (stream);
  return 1;
}

void
TcpBbr::InitRoundCounting ()
{
  NS_LOG_FUNCTION (this);
  m_nextRoundDelivered = 0;
  m_roundStart = false;
  m_roundCount = 0;
}

void
TcpBbr::InitFullPipe ()
{
  NS_LOG_FUNCTION (this);
  m_isPipeFilled = false;
  m_fullBandwidth = 0;
  m_fullBandwidthCount = 0;
}

void
TcpBbr::InitPacingRate (Ptr<TcpSocketState> tcb)
{
  NS_LOG_FUNCTION (this << tcb);

  if (!tcb->m_pacing)
    {
      NS_LOG_WARN ("BBR must use pacing");
      tcb->m_pacing = true;
    }
  Time rtt = tcb->m_lastRtt.Get () != Time::Max () ? tcb->m_lastRtt.Get () : MilliSeconds (1);
  DataRate nominalBandwidth (tcb->m_initialCWnd * tcb->m_segmentSize * 8 / rtt.GetSeconds ());
  tcb->m_pacingRate = DataRate (m_pacingGain * nominalBandwidth.GetBitRate ());
}

void
TcpBbr::EnterStartup ()
{
  NS_LOG_FUNCTION (this);
  SetBbrState (BbrMode_t::BBR_STARTUP);
  m_pacingGain = m_highGain;
  m_cWndGain = m_highGain;
}

void
TcpBbr::HandleRestartFromIdle (Ptr<TcpSocketState> tcb, const RateSample * rs)
{
  NS_LOG_FUNCTION (this << tcb << rs);
  if (tcb->m_bytesInFlight == 0 && rs->m_isAppLimited)
    {
      m_idleRestart = true;
      if (m_state == BbrMode_t::BBR_PROBE_BW)
        {
          SetPacingRate (tcb, 1);
        }
    }
}

void
TcpBbr::SetPacingRate (Ptr<TcpSocketState> tcb, double gain)
{
  NS_LOG_FUNCTION (this << tcb << gain);
  DataRate rate (gain * m_maxBwFilter.GetBest ().GetBitRate ());
  rate = std::min (rate, tcb->m_maxPacingRate);
  if (m_isPipeFilled || rate > tcb->m_pacingRate)
    {
      tcb->m_pacingRate = rate;
    }
}

uint32_t
TcpBbr::InFlight (Ptr<TcpSocketState> tcb, double gain)
{
  NS_LOG_FUNCTION (this << tcb << gain);
  if (m_rtProp == Time::Max ())
    {
      return tcb->m_initialCWnd * tcb->m_segmentSize;
    }
  double quanta = 3 * m_sendQuantum;
  double estimatedBdp = m_maxBwFilter.GetBest () * m_rtProp / 8.0;
  return gain * estimatedBdp + quanta;
}

void
TcpBbr::AdvanceCyclePhase ()
{
  NS_LOG_FUNCTION (this);
  m_cycleStamp = Simulator::Now ();
  m_cycleIndex = (m_cycleIndex + 1) % GAIN_CYCLE_LENGTH;
  m_phaseTrace (m_state, m_cycleIndex, m_inflightHi);
  if (m_variant == BbrVar::BBR_HSR) 
    {
      m_pacingGain = PACING_GAIN_CYCLE_HSR [m_cycleIndex];
    }
  else if (m_variant == TcpBbr::BBR_DELAY)
    {
      m_pacingGain = PACING_GAIN_CYCLE_DELAY [m_cycleIndex];
    }
  else
    {
      m_pacingGain = PACING_GAIN_CYCLE [m_cycleIndex];
    }  
}

bool
TcpBbr::IsNextCyclePhase (Ptr<TcpSocketState> tcb, const RateSample * rs)
{
  NS_LOG_FUNCTION (this << tcb << rs);
  bool isFullLength = (Simulator::Now () - m_cycleStamp) > m_rtProp;
  if (m_pacingGain == 1)
    {
      return isFullLength;
    }
  else if (m_pacingGain > 1)
    {
      return isFullLength && (rs->m_bytesLoss > 0 || rs->m_priorInFlight >= InFlight (tcb, m_pacingGain));
    }
  else
    {
      if (m_variant == BbrVar::BBR)
        {
          return isFullLength;
        }
      else if (m_variant == BbrVar::BBR_PRIME)
        {              
          return rs->m_priorInFlight <= InFlight (tcb, 1);
        }
      else
        {
          return isFullLength || rs->m_priorInFlight <= InFlight (tcb, 1);
        } 
    }
}

void
TcpBbr::CheckCyclePhase (Ptr<TcpSocketState> tcb, const RateSample * rs)
{
  NS_LOG_FUNCTION (this << tcb << rs);
  if (m_state == BbrMode_t::BBR_PROBE_BW && m_variant == BbrVar::BBR_PLUS)
    {
      DrainToTargetCycling (tcb, rs);
    }
  else if (m_state == BbrMode_t::BBR_PROBE_BW && IsNextCyclePhase (tcb, rs))
    {
      AdvanceCyclePhase ();
    }
}

void
TcpBbr::CheckFullPipe (const RateSample * rs)
{
  NS_LOG_FUNCTION (this << rs);
  if (m_isPipeFilled || !m_roundStart || rs->m_isAppLimited)
    {
      return;
    }

  /* Check if Bottleneck bandwidth is still growing*/
  if (m_maxBwFilter.GetBest ().GetBitRate () >= m_fullBandwidth.GetBitRate () * 1.25)
    {
      m_fullBandwidth = m_maxBwFilter.GetBest ();
      m_fullBandwidthCount = 0;
      return;
    }

  m_fullBandwidthCount++;
  if (m_fullBandwidthCount >= 3)
    {
      NS_LOG_DEBUG ("Pipe filled");
      m_isPipeFilled = true;
    }
}

void
TcpBbr::EnterDrain ()
{
  NS_LOG_FUNCTION (this);
  SetBbrState (BbrMode_t::BBR_DRAIN);
  m_pacingGain = 1.0 / m_highGain;
  m_cWndGain = m_highGain;
}

void
TcpBbr::EnterProbeBW (Ptr<TcpSocketState> tcb)
{
  NS_LOG_FUNCTION (this);
  SetBbrState (BbrMode_t::BBR_PROBE_BW);
  if (m_variant == BbrVar::BBR_V2)
    {
      // BBRv2 uses cwnd_gain = 2 throughout ProbeBW (Linux: bbr->params.cwnd_gain); the
      // inflight bounds (inflight_hi, headroom, inflight_lo) then cap the window. Without
      // this the gain kept its previous value: 2.89 after Drain, and 1 after any ProbeRTT.
      m_cWndGain = 2;
    }
  if (m_variant == BbrVar::BBR_V2 && m_cycleIndex == BbrBwPhase::BBR_BW_PROBE_NS)
    {
      EnterProbeDown (tcb);
    }
  else if (m_variant == BbrVar::BBR_V2 && m_cycleIndex != BbrBwPhase::BBR_BW_PROBE_NS)
    {
      EnterProbeDown (tcb);
      EnterProbeCruise ();
    }
  else
    {
      m_pacingGain = 1;
      m_cWndGain = 2;
      m_cycleIndex = GAIN_CYCLE_LENGTH - 1 - (int) m_uv->GetValue (0, 8);
      AdvanceCyclePhase ();
    }
}

void
TcpBbr::CheckDrain (Ptr<TcpSocketState> tcb)
{
  NS_LOG_FUNCTION (this << tcb);
  if (m_state == BbrMode_t::BBR_STARTUP && m_isPipeFilled)
    {
      EnterDrain ();
      ResetCongestionSignals ();
    }

  if (m_state == BbrMode_t::BBR_DRAIN && tcb->m_bytesInFlight <= InFlight (tcb, 1))
    {
      m_cycleIndex = BbrBwPhase::BBR_BW_PROBE_NS;
      EnterProbeBW (tcb);
      m_sentPacketNum = tcb->m_highTxMark;
    }
}

void
TcpBbr::UpdateRTprop (Ptr<TcpSocketState> tcb)
{
  NS_LOG_FUNCTION (this << tcb);
  // BBRv1 probes RTT when RTprop was not refreshed for 10 s; BBRv2 does so after 5 s.
  Time rtPropWindow = (m_variant == BbrVar::BBR_V2) ? m_probeRttIntervalV2 : m_rtPropFilterLen;
  m_rtPropExpired = Simulator::Now () > (m_rtPropStamp + rtPropWindow);
  if (tcb->m_lastRtt >= Seconds (0) && (tcb->m_lastRtt <= m_rtProp || m_rtPropExpired))
    {
      if (m_variant == BbrVar::BBR_HSR)
        {
          // NOTE: ns-3.44's TcpSocketState does not expose an RTT variance
          // (it lives in the RTT estimator). BBR_HSR's variance-padded RTprop
          // is therefore approximated with zero variance. This only affects the
          // experimental BBR_HSR variant, not BBR (v1) or BBR_V2.
          double rttVar = 0.0;
          m_rtProp = tcb->m_lastRtt + m_lambda * MilliSeconds (rttVar);
        }
      else 
        {
          m_rtProp = tcb->m_lastRtt;
        }
      m_rtPropStamp = Simulator::Now ();
    }
}

void
TcpBbr::EnterProbeRTT ()
{
  NS_LOG_FUNCTION (this);
  SetBbrState (BbrMode_t::BBR_PROBE_RTT);
  if (m_congestionDelay)
    {
      m_pacingGain = 0.75;
      m_cWndGain = 0.75;
    }
  else 
    {
      m_pacingGain = 1;
      m_cWndGain = 1;
    }
}

void
TcpBbr::SaveCwnd (Ptr<const TcpSocketState> tcb)
{
  NS_LOG_FUNCTION (this << tcb);
  if (tcb->m_congState != TcpSocketState::CA_RECOVERY && m_state != BbrMode_t::BBR_PROBE_RTT)
    {
      m_priorCwnd = tcb->m_cWnd;
    }
  else
    {
      m_priorCwnd = std::max (m_priorCwnd, tcb->m_cWnd.Get ());
    }
}

void
TcpBbr::RestoreCwnd (Ptr<TcpSocketState> tcb)
{
  NS_LOG_FUNCTION (this << tcb);
  tcb->m_cWnd = std::max (m_priorCwnd, tcb->m_cWnd.Get ());
}

void
TcpBbr::ExitProbeRTT (Ptr<TcpSocketState> tcb)
{
  NS_LOG_FUNCTION (this);
  // Reset lower bounds
  m_inflightLo = std::numeric_limits<int>::max ();
  m_bwLo = std::numeric_limits<int>::max ();
  if (m_isPipeFilled)
    {
      EnterProbeBW (tcb);
    }
  else
    {
      EnterStartup ();
    }
}

void
TcpBbr::HandleProbeRTT (Ptr<TcpSocketState> tcb)
{
  NS_LOG_FUNCTION (this << tcb);
  uint32_t totalBytes = m_delivered + tcb->m_bytesInFlight.Get ();
  m_appLimited = (totalBytes > 0 ? totalBytes : 1);

  if (m_probeRttDoneStamp == Seconds (0) &&
  ((tcb->m_bytesInFlight <= m_minPipeCwnd
      && m_variant != BbrVar::BBR_DELAY && m_variant != BbrVar::BBR_V2)
  || (tcb->m_bytesInFlight <= InFlight (tcb, 0.75) && m_variant == BbrVar::BBR_DELAY)
  // BBRv2 starts the ProbeRTT timer once inflight has drained to its ~0.5*BDP target,
  // matching the higher cwnd held in ModulateCwndForProbeRTT.
  || (tcb->m_bytesInFlight <= std::max<uint32_t> (InFlight (tcb, 0.5), m_minPipeCwnd)
      && m_variant == BbrVar::BBR_V2)))
    {
      m_probeRttDoneStamp = Simulator::Now () + m_probeRttDuration;
      m_probeRttRoundDone = false;
      m_nextRoundDelivered = m_delivered;
    }
  else if (m_probeRttDoneStamp != Seconds (0))
    {
      if (m_roundStart)
        {
          m_probeRttRoundDone = true;
        }
      if (m_probeRttRoundDone && Simulator::Now () > m_probeRttDoneStamp)
        {
          m_rtPropStamp = Simulator::Now ();
          m_baseRtt = Time::Max ();
          m_srtt = Seconds (0);
          RestoreCwnd (tcb);
          ExitProbeRTT (tcb);
        }
    }
}

void
TcpBbr::CheckProbeRTT (Ptr<TcpSocketState> tcb)
{
  NS_LOG_FUNCTION (this << tcb);
  NS_LOG_DEBUG (Simulator::Now () << "WhichState " << WhichState (m_state) << " m_rtPropExpired " << m_rtPropExpired << " !m_idleRestart " << !m_idleRestart);
  if (m_state != BbrMode_t::BBR_PROBE_RTT && (m_rtPropExpired || m_congestionDelay) && !m_idleRestart)
    {
      EnterProbeRTT ();
      SaveCwnd (tcb);
      m_probeRttDoneStamp = Seconds (0);
      m_ackPhase = BbrAckPhase::BBR_ACK_PROBE_STOPPING;
    }

  if (m_state == BbrMode_t::BBR_PROBE_RTT)
    {
      HandleProbeRTT (tcb);
    }

  m_idleRestart = false;
}

void
TcpBbr::SetSendQuantum (Ptr<TcpSocketState> tcb)
{
  NS_LOG_FUNCTION (this << tcb);
  m_sendQuantum = 1 * tcb->m_segmentSize;
/*TODO
  Since TSO can't be implemented in ns-3
  if (tcb->m_pacingRate < DataRate ("1.2Mbps"))
    {
      m_sendQuantum = 1 * tcb->m_segmentSize;
    }
  else if (tcb->m_pacingRate < DataRate ("24Mbps"))
    {
      m_sendQuantum  = 2 * tcb->m_segmentSize;
    }
  else
    {
      m_sendQuantum = std::min (tcb->m_pacingRate.GetBitRate () * MilliSeconds (1).GetMilliSeconds () / 8, (uint64_t) 64000);
    }*/
}

void
TcpBbr::UpdateTargetCwnd (Ptr<TcpSocketState> tcb)
{
  NS_LOG_FUNCTION (this << tcb);
  m_targetCWnd = InFlight (tcb, m_cWndGain);
}

void
TcpBbr::ModulateCwndForRecovery (Ptr<TcpSocketState> tcb, const RateSample * rs)
{
  NS_LOG_FUNCTION (this << tcb << rs);
  if ( rs->m_bytesLoss > 0)
    {
      // Signed arithmetic: the lost bytes can exceed cwnd, and an unsigned subtraction
      // would wrap around to ~4 GB instead of flooring at one segment.
      int64_t reduced = (int64_t) tcb->m_cWnd.Get () - (int64_t) rs->m_bytesLoss;
      tcb->m_cWnd = (uint32_t) std::max<int64_t> (reduced, tcb->m_segmentSize);
    }

  if (m_packetConservation)
    {
      tcb->m_cWnd = std::max (tcb->m_cWnd.Get (), tcb->m_bytesInFlight.Get () + tcb->m_lastAckedSackedBytes);
    }
}

void
TcpBbr::ModulateCwndForProbeRTT (Ptr<TcpSocketState> tcb)
{
  NS_LOG_FUNCTION (this << tcb);
  if (m_state == BbrMode_t::BBR_PROBE_RTT)
    {
      if (m_variant == BbrVar::BBR_DELAY)
        {
          tcb->m_cWnd = InFlight (tcb, 0.75);
        }
      else if (m_variant == BbrVar::BBR_V2)
        {
          // BBRv2 holds ~0.5*BDP in flight during ProbeRTT (probe_rtt_cwnd_gain),
          // instead of crashing to min_pipe_cwnd like BBRv1. This still drains the
          // queue enough to sample min-RTT but wastes far less throughput.
          uint32_t probeRttCwnd = std::max<uint32_t> (InFlight (tcb, 0.5), m_minPipeCwnd);
          tcb->m_cWnd = std::min (tcb->m_cWnd.Get (), probeRttCwnd);
        }
      else
        {
          tcb->m_cWnd = std::min (tcb->m_cWnd.Get (), m_minPipeCwnd);
        }
    }
}

void
TcpBbr::SetCwnd (Ptr<TcpSocketState> tcb, const RateSample * rs)
{
  NS_LOG_FUNCTION (this << tcb << rs);
  UpdateTargetCwnd (tcb);

  if (tcb->m_congState == TcpSocketState::CA_RECOVERY)
    {
      ModulateCwndForRecovery (tcb, rs);
    }

  if (!m_packetConservation)
    {
      if (m_isPipeFilled)
        {
          tcb->m_cWnd = std::min (tcb->m_cWnd.Get () + (uint32_t) tcb->m_lastAckedSackedBytes, m_targetCWnd);
        }
      else if (tcb->m_cWnd < m_targetCWnd || m_delivered < tcb->m_initialCWnd * tcb->m_segmentSize)
        {
          tcb->m_cWnd = tcb->m_cWnd.Get () + tcb->m_lastAckedSackedBytes;
        }
      tcb->m_cWnd = std::max (tcb->m_cWnd.Get (), m_minPipeCwnd);
    }
  ModulateCwndForProbeRTT (tcb);
  if (tcb->m_congState == TcpSocketState::CA_RECOVERY)
    {
      m_packetConservation = false;
    }
}

void
TcpBbr::UpdateRound (Ptr<TcpSocketState> tcb, const RateSample * rs)
{
  NS_LOG_FUNCTION (this << tcb << rs);
  if (rs->m_priorDelivered >= m_nextRoundDelivered)
    {
      m_nextRoundDelivered = m_delivered;
      m_roundCount++;
      m_roundStart = true;
    }
  else
    {
      m_roundStart = false;
    }
}

void
TcpBbr::UpdateBtlBw (Ptr<TcpSocketState> tcb, const RateSample * rs)
{
  NS_LOG_FUNCTION (this << tcb << rs);
  if (rs->m_deliveryRate == 0)
    {
      return;
    }

  UpdateRound (tcb, rs);

  if (rs->m_deliveryRate >= m_maxBwFilter.GetBest () || !rs->m_isAppLimited)
    {
      m_maxBwFilter.Update (rs->m_deliveryRate, m_roundCount);
    }
}

void
TcpBbr::UpdateModelAndState (Ptr<TcpSocketState> tcb, const RateSample * rs)
{
  NS_LOG_FUNCTION (this << tcb << rs);
  UpdateBtlBw (tcb, rs);
  if (m_variant == BbrVar::BBR_DELAY)
    {
      CheckCongestionDelay (tcb);
    }
  if (m_variant != BbrVar::BBR_V2)
    {
      CheckCyclePhase (tcb, rs);
    }
  if (m_variant == BbrVar::BBR_V2)
    {
      if (m_enableExp)
        {
          m_ecnFactor = 1.0 / 2;
        }
      if (m_roundStart)
        {
          m_roundsSinceProbe = m_roundsSinceProbe + 1;
          UpdateEcn (tcb, rs);
        }
      UpdateCongestionSignals (tcb, rs);
      CheckExcessiveLossStartup (tcb, rs);
    }
  CheckFullPipe (rs);
  CheckDrain (tcb);
  if (m_variant == BbrVar::BBR_V2)
    {
      UpdateCyclePhase (tcb, rs);
    }
  UpdateRTprop (tcb);
  CheckProbeRTT (tcb);
}

void
TcpBbr::UpdateControlParameters (Ptr<TcpSocketState> tcb, const RateSample * rs)
{
  NS_LOG_FUNCTION (this << tcb << rs);
  SetPacingRate (tcb, m_pacingGain);
  SetSendQuantum (tcb);
  SetCwnd (tcb, rs);
  if (m_variant == BbrVar::BBR_V2)
    {
      BoundCwndForInflightModel (tcb);
      m_lossInCycle |= m_freshLost > 0;
      m_ecnInCycle |= m_deliveredEce > 0;
    }
}

std::string
TcpBbr::WhichState (BbrMode_t mode) const
{
  switch (mode)
    {
    case 0:
      return "BBR_STARTUP";
    case 1:
      return "BBR_DRAIN";
    case 2:
      return "BBR_PROBE_BW";
    case 3:
      return "BBR_PROBE_RTT";
    }
  NS_ASSERT (false);
}

void
TcpBbr::SetBbrState (BbrMode_t mode)
{
  NS_LOG_FUNCTION (this << mode);
  NS_LOG_DEBUG (Simulator::Now () << " Changing from " << WhichState (m_state) << " to " << WhichState (mode));
  m_state = mode;
  m_phaseTrace (m_state, m_cycleIndex, m_inflightHi);
}

uint32_t
TcpBbr::GetBbrState ()
{
  NS_LOG_FUNCTION (this);
  return m_state;
}

double
TcpBbr::GetCwndGain ()
{
  NS_LOG_FUNCTION (this);
  return m_cWndGain;
}

double
TcpBbr::GetPacingGain ()
{
  NS_LOG_FUNCTION (this);
  return m_pacingGain;
}

std::string
TcpBbr::GetName () const
{
  return "TcpBbr";
}

bool
TcpBbr::HasCongControl () const
{
  NS_LOG_FUNCTION (this);
  return true;
}

void
TcpBbr::CongControl (Ptr<TcpSocketState> tcb,
                     const TcpRateOps::TcpRateConnection& rc,
                     const TcpRateOps::TcpRateSample& rs)
{
  NS_LOG_FUNCTION (this << tcb << &rs);
  m_delivered = rc.m_delivered;
  if (m_variant == BbrVar::BBR_V2 && m_enableEcn)
    {
      // The socket sets ECN_ECE_RCVD while processing an ACK that echoes CE, so
      // count the bytes this ACK (S)ACKed as CE-marked delivered data.
      m_isEce = tcb->m_ecnState == TcpSocketState::ECN_ECE_RCVD;
      if (m_isEce)
        {
          m_deliveredEce += rs.m_ackedSacked;
          m_ecnInRound = 1;
          NS_LOG_DEBUG ("ECE: delivered_ce=" << m_deliveredEce << " delivered=" << m_delivered);
        }
    }
  if (m_variant == BbrVar::BBR_V2)
    {
      UpdateFlightLoss (tcb);
    }
  UpdateModelAndState (tcb, &rs);
  UpdateControlParameters (tcb, &rs);
}

void
TcpBbr::UpdateFlightLoss (Ptr<TcpSocketState> tcb)
{
  NS_LOG_FUNCTION (this << tcb);
  uint64_t lostTotal = tcb->m_lostBytesTotal;
  m_freshLost = static_cast<uint32_t> (lostTotal - m_lastLostTotal);
  m_lastLostTotal = lostTotal;

  Time now = Simulator::Now ();
  Time rtt = tcb->m_lastRtt.Get ();
  if (rtt <= Seconds (0) || rtt == Time::Max ())
    {
      rtt = (m_rtProp == Time::Max ()) ? MilliSeconds (100) : m_rtProp;
    }

  // Keep one sample that is at least one round trip old: it describes the moment at
  // which the data acknowledged now was sent.
  while (m_flightHistory.size () > 1 && m_flightHistory[1].time <= now - rtt)
    {
      m_flightHistory.pop_front ();
    }
  if (m_flightHistory.empty ())
    {
      m_flightLost = m_freshLost;
      m_flightTxInFlight = tcb->m_bytesInFlight.Get ();
    }
  else
    {
      m_flightLost = lostTotal - m_flightHistory.front ().lostTotal;
      m_flightTxInFlight = m_flightHistory.front ().inflight;
    }
  m_flightHistory.push_back ({now, lostTotal, tcb->m_bytesInFlight.Get ()});
}

void
TcpBbr::CongestionStateSet (Ptr<TcpSocketState> tcb,
                            const TcpSocketState::TcpCongState_t newState)
{
  NS_LOG_FUNCTION (this << tcb << newState);
  if (newState == TcpSocketState::CA_OPEN && !m_isInitialized)
    {
      NS_LOG_DEBUG ("CongestionStateSet triggered to CA_OPEN :: " << newState);
      m_rtProp = tcb->m_lastRtt.Get () != Time::Max () ? tcb->m_lastRtt.Get () : Time::Max ();
      m_rtPropStamp = Simulator::Now ();
      m_priorCwnd = tcb->m_initialCWnd * tcb->m_segmentSize;
      m_targetCWnd = tcb->m_initialCWnd * tcb->m_segmentSize;
      m_minPipeCwnd = 4 * tcb->m_segmentSize;
      m_sendQuantum = 1 * tcb->m_segmentSize;
      m_maxBwFilter = MaxBandwidthFilter_t (m_bandwidthWindowLength, DataRate (0), 0);
      InitRoundCounting ();
      InitFullPipe ();
      EnterStartup ();
      InitPacingRate (tcb);
      m_isInitialized = true;
    }
  else if (newState == TcpSocketState::CA_LOSS)
    {
      NS_LOG_DEBUG ("CongestionStateSet triggered to CA_LOSS :: " << newState);
      SaveCwnd (tcb);
      m_roundStart = true;
      if (IsProbingBandwidth () && m_inflightLo == std::numeric_limits<int>::max ())
        {
          m_inflightLo = m_priorCwnd;
        }
    }
  else if (newState == TcpSocketState::CA_RECOVERY)
    {
      NS_LOG_DEBUG ("CongestionStateSet triggered to CA_RECOVERY :: " << newState);
      SaveCwnd (tcb);
      tcb->m_cWnd = tcb->m_bytesInFlight + std::max (tcb->m_lastAckedSackedBytes, tcb->m_segmentSize);
      m_packetConservation = true;
    }
}

void
TcpBbr::CwndEvent (Ptr<TcpSocketState> tcb,
                   const TcpSocketState::TcpCAEvent_t event)
{
  NS_LOG_FUNCTION (this << tcb << event);
  if (event == TcpSocketState::CA_EVENT_COMPLETE_CWR)
    {
      NS_LOG_DEBUG ("CwndEvent triggered to CA_EVENT_COMPLETE_CWR :: " << event);
      m_packetConservation = false;
      RestoreCwnd (tcb);
    }
  else if (event == TcpSocketState::CA_EVENT_TX_START)
    {
      NS_LOG_DEBUG ("CwndEvent triggered to CA_EVENT_TX_START :: " << event);
      if (tcb->m_bytesInFlight == 0 && m_appLimited)
        {
          m_idleRestart = true;
          if (m_state == BbrMode_t::BBR_PROBE_BW && m_appLimited)
            {
              SetPacingRate (tcb, 1);
            }
        }
    }
  else if (event == TcpSocketState::CA_EVENT_ECN_IS_CE)
    {
      // BBRv2's per-ACK ECN-CE delivered accounting (m_deliveredEce) relied on
      // extra fields the original ns-3.27 fork added to TcpSocketState and the
      // rate sample (m_rs.m_priorDeliveredEce, etc.). Those do not exist in
      // ns-3.44, so ECN-CE bookkeeping is disabled here. BBRv2 ECN support is
      // opt-in (EnableEcn, default false) and is not used by the default
      // loss-based comparison; wiring it up would require core rate-tracking
      // changes in tcp-socket-base/tcp-rate-ops.
    }
}

uint32_t
TcpBbr::GetBbrVariant ()
{
  NS_LOG_FUNCTION (this);
  return m_variant;
}

void 
TcpBbr::SetBbrVariant (BbrVar variant)
{
  NS_LOG_FUNCTION (this << variant);
  m_variant = variant;
}

void
TcpBbr::DrainToTargetCycling (Ptr<TcpSocketState> tcb, const RateSample *rs)
{
  NS_LOG_FUNCTION (this << tcb << rs);
  if (m_state != BbrMode_t::BBR_PROBE_BW)
    {
      return;
    }
  
  if ((Simulator::Now () - m_cycleStamp) > m_cycleLength * m_rtProp)
    {
      m_cycleStamp = Simulator::Now ();
      m_cycleLength = GAIN_CYCLE_LENGTH - (int) m_uv->GetValue (0, m_cycleRand);
      SetCycleIndex (BbrBwPhase::BBR_BW_PROBE_UP);
      return;
    }

  if (m_pacingGain == PACING_GAIN_CYCLE [BbrBwPhase::BBR_BW_PROBE_CRUISE])
    {
      return;
    }

  if (m_pacingGain < PACING_GAIN_CYCLE [BbrBwPhase::BBR_BW_PROBE_CRUISE])
    {
      if (rs->m_priorInFlight <= InFlight (tcb, 1))
        {
          SetCycleIndex (BbrBwPhase::BBR_BW_PROBE_CRUISE);
        }
      return;
    }
  if ((Simulator::Now () - m_cycleStamp) > m_rtProp && ((rs->m_priorInFlight <= InFlight (tcb, m_pacingGain)) || 
        rs->m_bytesLoss > 0 || rs->m_isAppLimited))
    {
      SetCycleIndex (BbrBwPhase::BBR_BW_PROBE_DOWN);
      return;
    }
}

void
TcpBbr::SetCycleIndex (BbrBwPhase index)
{
  NS_LOG_FUNCTION (this << index);
  m_cycleIndex = index;
  m_pacingGain = PACING_GAIN_CYCLE [m_cycleIndex];
  m_phaseTrace (m_state, m_cycleIndex, m_inflightHi);
}

void
TcpBbr::CheckCongestionDelay (Ptr<TcpSocketState> tcb)
{
  NS_LOG_FUNCTION (this << tcb);
  if (m_state == BbrMode_t::BBR_PROBE_BW && tcb->m_lastAckedSeq > m_sentPacketNum)
    {
      if (m_baseRtt != Time::Max ())
        {
          int64_t m_old_srtt = m_srtt.GetMilliSeconds ();
          int64_t m_new_rtt = tcb->m_lastRtt.Get ().GetMilliSeconds ();
          int64_t m_new_srtt = (1 - m_alphaSrtt) * m_old_srtt + m_alphaSrtt * m_new_rtt;
          m_srtt = MilliSeconds (m_new_srtt);

          if (m_srtt < m_baseRtt)
            {
              m_baseRtt = m_srtt; 
            }
        }
      else 
        {
          m_srtt = tcb->m_lastRtt;
          m_baseRtt = m_srtt;
        }
    }
  if (m_baseRtt != Time::Max () && m_state == BbrMode_t::BBR_PROBE_BW && m_srtt > (m_baseRtt * m_beta))
    {
      m_congestionDelay = true;
      m_sentPacketNum = tcb->m_highTxMark;
    }
}

void
TcpBbr::UpdateCongestionSignals (Ptr<TcpSocketState> tcb, const RateSample * rs)
{
  NS_LOG_FUNCTION (this << tcb << rs);
  m_lossRoundStart = 0;
  if (rs->m_interval <= Seconds (0) || !rs->m_ackedSacked)
    {
      return;
    }

  if (rs->m_deliveryRate > m_maxBwFilter.GetBest () || !rs->m_isAppLimited)
    {
      m_maxBwFilter.Update (rs->m_deliveryRate, m_roundCount);
      m_bwMax[1] = m_maxBwFilter.GetBest ();
    }

  m_lossInRound |= (m_freshLost > 0);

  // Update bw and inflight data from latest round trip
  m_bwLatest = m_bwLatest > rs->m_deliveryRate ? m_bwLatest : rs->m_deliveryRate;
  uint32_t deliveredLatest = rs->m_delivered > 0 ? static_cast<uint32_t> (rs->m_delivered) : 0;
  m_inflightLatest = std::max (m_inflightLatest, deliveredLatest);

  if (rs->m_priorDelivered < m_lossRoundDelivered)
    {
      return;
    }
  
  // Per round trip updates
  m_lossRoundDelivered = m_delivered;
  m_lossRoundStart = 1;
  m_prevRoundDeliveredStart = m_roundDeliveredStart;
  m_prevRoundDeliveredEceStart = m_roundDeliveredEceStart;
  m_roundDeliveredStart = m_delivered;
  m_roundDeliveredEceStart = m_deliveredEce;
  AdaptLowerBounds (tcb);

  // Update latest filters
  m_lossInRound = 0;
  m_ecnInRound = 0;
  m_bwLatest = rs->m_deliveryRate;
  m_inflightLatest = rs->m_delivered;
}

void
TcpBbr::ResetCongestionSignals ()
{
  NS_LOG_FUNCTION (this);
  m_lossInRound = 0;
  m_ecnInRound = 0;
  m_lossInCycle = 0;
  m_ecnInCycle = 0;
  m_bwLatest = 0;
  m_inflightLatest = 0;
}

bool
TcpBbr::IsProbingBandwidth ()
{
  NS_LOG_FUNCTION (this);
  return m_state == BbrMode_t::BBR_STARTUP || (m_state == BbrMode_t::BBR_PROBE_BW && 
            (m_cycleIndex == BbrBwPhase::BBR_BW_PROBE_UP || m_cycleIndex == BbrBwPhase::BBR_BW_PROBE_REFILL));
}

void
TcpBbr::AdaptLowerBounds (Ptr<TcpSocketState> tcb)
{
  NS_LOG_FUNCTION (this << tcb);
  // Don't adjust lower bounds if probing for bandwidth
  if (IsProbingBandwidth ())
    {
      return;
    }

  uint32_t ecnInflightLo = std::numeric_limits<int>::max ();
  DataRate ecnBwLo (std::numeric_limits<int>::max ());

  // Adjust to ECN
  if (m_ecnInRound && m_enableEcn)
    {
      if (m_enableExp && m_bwLo == std::numeric_limits<int>::max ())
        {
          m_bwLo = m_bwMax[0] > m_bwMax[1] ? m_bwMax[0] : m_bwMax[1];
        }
      if (m_inflightLo == std::numeric_limits<int>::max ())
        {
          m_inflightLo = tcb->m_cWnd;
        }
      ecnInflightLo = m_inflightLo * (1 - (m_ecnAlpha * m_ecnFactor));
      NS_LOG_DEBUG ("ECN cut: alpha=" << m_ecnAlpha << " inflight_lo " << m_inflightLo << " -> " << ecnInflightLo);
      if (m_enableExp)
        {
          uint64_t m_bwLoTmp = m_bwLo.GetBitRate () * (1 - (m_ecnAlpha * m_ecnFactor));
          DataRate m_bwLoRes (m_bwLoTmp);
          ecnBwLo = m_bwLoRes;
        }
    }
  
  // Adjust to loss
  if (m_lossInRound)
    {
      if (m_bwLo == std::numeric_limits<int>::max ())
        {
          m_bwLo = m_bwMax[0] > m_bwMax[1] ? m_bwMax[0] : m_bwMax[1];
        }
      if (m_inflightLo == std::numeric_limits<int>::max ())
        {
          m_inflightLo = tcb->m_cWnd;
        }
      uint64_t m_bwLoTmp = m_bwLo.GetBitRate () * (1 - m_bbrBeta);
      DataRate m_bwLoRes (m_bwLoTmp);
      m_bwLo = std::max (m_bwLatest, m_bwLoRes);
      m_inflightLo = std::max<uint32_t> (m_inflightLatest, m_inflightLo * (1 - m_bbrBeta));
    }

    m_inflightLo = std::min (m_inflightLo, ecnInflightLo);
    if (m_enableExp)
      {
        m_bwLo = m_bwLo > ecnBwLo ? ecnBwLo : m_bwLo;
      }
}

bool
TcpBbr::AdaptUpperBounds (Ptr<TcpSocketState> tcb, const RateSample * rs)
{
  NS_LOG_FUNCTION (this << tcb << rs);
  
  // Track bw/loss samples when probing
  if (m_ackPhase == BbrAckPhase::BBR_ACK_PROBE_STARTING && m_roundStart)
    {
      m_ackPhase = BbrAckPhase::BBR_ACK_PROBE_FEEDBACK;
    }

  // End sampling from probing phase 
  if (m_ackPhase == BbrAckPhase::BBR_ACK_PROBE_STOPPING && m_roundStart)
    {
      m_bwProbeSamples = 0;
      m_ackPhase = BbrAckPhase::BBR_ACKS_INIT;
      if (m_state == BbrMode_t::BBR_PROBE_BW && !rs->m_isAppLimited)
        {
          // Current bw sample is best recent max bw so advance window to forget previous samples
          AdvanceBwMaxFilter ();
        }

      if (m_state == BbrMode_t::BBR_PROBE_BW && m_isRiskyProbe && !m_prevProbeTooHigh)
        {
          // If probe hit inflight_hi without loss, probe again
          EnterProbeRefill (tcb, 0);
          return true;
        }
    }

  if (IsInflightTooHigh (tcb, rs))
    {
      if (m_bwProbeSamples > 0)
        {
          // Handle if sample is from bw probing
          HandleInflightTooHigh (tcb, rs);
        }
    }
  else
    {
      m_bwProbeSampleOk |= m_bwProbeSamples;

      // Safe loss rate, adjust upper bound
      if (m_enableExp && m_inflightHi == std::numeric_limits<int>::max () && m_bwHi == std::numeric_limits<int>::max ())
        {
          return false;
        }
      else if (!m_enableExp && m_inflightHi == std::numeric_limits<int>::max ())
        {
          return false;
        }
      
      
      if (tcb->m_bytesInFlight > m_inflightHi)
        {
          m_inflightHi = tcb->m_bytesInFlight;
          m_phaseTrace (m_state, m_cycleIndex, m_inflightHi);
        }
      
      if (m_enableExp && rs->m_deliveryRate > m_bwHi)
        {
          m_bwHi = rs->m_deliveryRate;
        }

      if (m_state == BbrMode_t::BBR_PROBE_BW && m_cycleIndex == BbrBwPhase::BBR_BW_PROBE_UP)
        {
          ProbeInflightHighUpward (tcb, rs);
        }
    }

  return false;
}

void
TcpBbr::CheckExcessiveLossStartup (Ptr<TcpSocketState> tcb, const RateSample * rs)
{
  NS_LOG_FUNCTION (this << tcb << rs);

  if (m_state != BbrMode_t::BBR_STARTUP)
    {
      return;
    }

  if (m_isPipeFilled)
    {
      return;
    }

  // Check loss rate at end of each round trip
  if (m_freshLost && m_startupLossEvents < 0xf)
    {
      m_startupLossEvents++;
    }

  // Exit if loss is too high
  if (m_fullLossCount && m_lossRoundStart && tcb->m_congState == TcpSocketState::CA_RECOVERY &&
        m_startupLossEvents >= m_fullLossCount && IsInflightTooHigh (tcb, rs))
    {
      m_isPipeFilled = true;
      m_inflightHi = InFlight(tcb, 1);
      m_phaseTrace (m_state, m_cycleIndex, m_inflightHi);
    }

  if (m_lossRoundStart)
    {
      m_startupLossEvents = 0;
    }
}

bool
TcpBbr::IsInflightTooHigh (Ptr<TcpSocketState> tcb, const RateSample * rs)
{
  NS_LOG_FUNCTION (this << tcb << rs);

  // Loss rate over the last round trip: bytes lost during the flight of the data being
  // acknowledged, against the data that was in flight when it was sent (Linux: rs->lost
  // and rs->tx_in_flight). Comparing only the losses reported by one ACK, as the ported
  // code did, needs more than 2% of the window to be lost at once.
  if (m_flightLost > 0 && m_flightTxInFlight > 0)
    {
      if (m_flightLost > (m_flightTxInFlight * m_lossThresh))
        {
          return true;
        }
    }

  uint32_t delivered = m_delivered - m_prevRoundDeliveredStart;
  uint64_t deliveredEce = m_deliveredEce - m_prevRoundDeliveredEceStart;
  if (deliveredEce > 0 && delivered > 0 && m_enableEcn)
    {
      double ceRatio = static_cast<double> (deliveredEce) / delivered;
      if (m_enableExp && ceRatio > m_ecnThresh)
        {
          return true;
        }
      else if (!m_enableExp && ceRatio >= m_ecnThresh)
        {
          return true;
        }
    }
  return false;
}

void
TcpBbr::HandleInflightTooHigh (Ptr<TcpSocketState> tcb, const RateSample * rs)
{
  NS_LOG_FUNCTION (this << tcb << rs);
  m_prevProbeTooHigh = true;
  m_bwProbeSamples = 0;
  if (!rs->m_isAppLimited)
    {
      m_inflightHi = std::max<uint32_t> (tcb->m_bytesInFlight, TargetInflight () * (1 - m_bbrBeta));
      m_phaseTrace (m_state, m_cycleIndex, m_inflightHi);
      if (m_enableExp)
        {
          HandleInflightTooHighEcn ();
        }
    }
  if (m_state == BbrMode_t::BBR_PROBE_BW && m_cycleIndex == BbrBwPhase::BBR_BW_PROBE_UP)
    {
      EnterProbeDown (tcb);
    }
}

void
TcpBbr::HandleInflightTooHighEcn ()
{
  if (m_enableEcn && m_enableExp && m_bwProbeSampleOk)
    {
      if (m_bwHi == std::numeric_limits<int>::max ())
        {
          m_bwHi = m_bwMax[0] > m_bwMax[1] ? m_bwMax[0] : m_bwMax[1];
        }
      uint64_t m_bwHiTmp = m_bwHi.GetBitRate () * (1 - (m_ecnAlpha * m_ecnFactor));
      DataRate m_bwHiRes (m_bwHiTmp);
      m_bwHi = m_bwHiRes;
    }
}

void
TcpBbr::AdvanceBwMaxFilter ()
{
  NS_LOG_FUNCTION (this);

  if (m_bwMax[1] == 0)
    {
      return;
    }
  m_bwMax[0] = m_bwMax[1];
  m_bwMax[1] = 0;
}

uint32_t
TcpBbr::TargetInflight ()
{
  NS_LOG_FUNCTION (this);
  DataRate maxBw = m_bwMax[0] > m_bwMax[1] ? m_bwMax[0] : m_bwMax[1];
  DataRate estBw;
  if (m_enableExp)
    {
      DataRate minBw = m_bwLo > m_bwHi ? m_bwHi : m_bwLo;
      estBw = maxBw > minBw ? minBw : maxBw;
    }
  else
    {
      estBw = maxBw > m_bwLo ? m_bwLo : maxBw;
    }
  
  double bdp = estBw * m_rtProp / 8.0;
  double quanta = 3 * m_sendQuantum;
  return bdp + quanta;
}

void
TcpBbr::ProbeInflightHighUpward (Ptr<TcpSocketState> tcb, const RateSample * rs)
{
  NS_LOG_FUNCTION (this << tcb << rs);

  // Don't grow inflight_hi if it is not fully used (Linux: !is_cwnd_limited || cwnd < inflight_hi)
  if (!tcb->m_isCwndLimited || tcb->m_cWnd < m_inflightHi)
    {
      m_bwProbeUpAcks = 0;
      return;
    }

  // For each m_bwProbeUpCount packets (S)Acked, increase inflight_hi by 1 packet
  m_bwProbeUpAcks += rs->m_ackedSacked;
  uint32_t upCountBytes = m_bwProbeUpCount * tcb->m_segmentSize;
  if (m_bwProbeUpAcks >= upCountBytes)
    {
      uint32_t delta = m_bwProbeUpAcks / upCountBytes;
      m_bwProbeUpAcks -= delta * upCountBytes;
      m_inflightHi += delta * tcb->m_segmentSize;
      m_phaseTrace (m_state, m_cycleIndex, m_inflightHi);
    }

  if (m_roundStart)
    {
      RaiseInflightHiSlope (tcb);
    }
}

void
TcpBbr::RaiseInflightHiSlope (Ptr<TcpSocketState> tcb)
{
  NS_LOG_FUNCTION (this << tcb);

  // Calculate packets (S)Acked per inflight_hi increment
  uint32_t roundGrowth = 1 << m_bwProbeUpRounds;
  m_bwProbeUpRounds = std::min<uint32_t> (m_bwProbeUpRounds + 1, 30);
  m_bwProbeUpCount = std::max<uint32_t> (tcb->m_cWnd / tcb->m_segmentSize / roundGrowth, 1);
}

uint32_t
TcpBbr::InflightWithHeadroom ()
{
  NS_LOG_FUNCTION (this);

  if (m_inflightHi == std::numeric_limits<int>::max ())
    {
      return std::numeric_limits<int>::max ();
    }

  uint32_t headroom = m_inflightHi * m_inflightHeadroom;
  return std::max (m_inflightHi - headroom, m_minPipeCwnd);
}

bool
TcpBbr::IsTimeToProbe (Ptr<TcpSocketState> tcb)
{
  NS_LOG_FUNCTION (this << tcb);
  // Time to probe again once the randomised 2-3 s wait since the start of DOWN has elapsed
  // (the ported code used one RTprop here, which made the flow re-probe almost at once).
  bool isFullLength = (Simulator::Now () - m_cycleStamp) > m_bwProbeWait;

  // If ECN marked and no ECN in ACK, reprobe
  if (m_enableExp && m_enableEcn && m_ecnInCycle && !m_lossInCycle && !m_isEce)
    {
      if (m_inflightHi != std::numeric_limits<int>::max ())
        {
          m_inflightHi++;
          uint64_t m_bwHiTmp = m_bwHi.GetBitRate () + (m_bwHi.GetBitRate () / m_rtProp.GetSeconds ());
          DataRate newBw (m_bwHiTmp);
          m_bwHi = newBw;
        }
      EnterProbeRefill (tcb, 0);
      return true;
    }

  if (isFullLength || IsTimeToProbeRenoCoexistence ())
    {
      EnterProbeRefill (tcb, 0);
      return true;
    }
  return false;
}

bool
TcpBbr::IsTimeToCruise (Ptr<TcpSocketState> tcb)
{
  NS_LOG_FUNCTION (this << tcb);

  // Reduce inflight to leave headroom
  if (tcb->m_bytesInFlight.Get () > InflightWithHeadroom ())
    {
      return false;
    }

  // Hold the sub-unity gain of DOWN until inflight is back to one BDP ("drain to target",
  // the default of Linux BBRv2). The ported code also left DOWN after one RTprop, which
  // let the queue of the previous probe survive into CRUISE.
  return tcb->m_bytesInFlight.Get () <= InFlight (tcb, 1);
}

bool
TcpBbr::IsTimeToProbeRenoCoexistence ()
{
  NS_LOG_FUNCTION (this);
  uint32_t rounds = m_bwProbeMaxRounds;
  uint32_t renoGain = 1;
  // Reno-coexistence bound counted in packets (Linux: min(63, target inflight in packets)).
  uint32_t segment = std::max<uint32_t> (m_minPipeCwnd / 4, 1);
  uint32_t inflight = TargetInflight () / segment;
  rounds = std::min (rounds, inflight * renoGain);
  return m_roundsSinceProbe >= rounds;
}

void
TcpBbr::UpdateCyclePhase (Ptr<TcpSocketState> tcb, const RateSample * rs)
{
  NS_LOG_FUNCTION (this << tcb << rs);
  if (m_state != BbrMode_t::BBR_PROBE_BW || !m_isPipeFilled || AdaptUpperBounds (tcb, rs))
    {
      return;
    }

  bool isFullLength = (Simulator::Now () - m_cycleStamp) > m_rtProp;
  bool isQueuing = false;

  switch (m_cycleIndex)
  {
  // Pace at estimated bdp, if loss encountered pacing slowed down
  case BbrBwPhase::BBR_BW_PROBE_CRUISE:
    if (IsTimeToProbe (tcb))
      {
        return;
      }
    break;
  // Refill the pipe and probe further
  case BbrBwPhase::BBR_BW_PROBE_REFILL:
    if (m_roundStart)
      {
        m_bwProbeSamples = 1;
        EnterProbeUp (tcb);
      }
    break;
  // Increase pacing gain to probe for bw, exit if hit inflight_hi, loss rate too high or min rtt elapsed
  case BbrBwPhase::BBR_BW_PROBE_UP:
    if (m_prevProbeTooHigh && rs->m_priorInFlight >= m_inflightHi)
      {
        m_isRiskyProbe = true;
      }
    else if (isFullLength && rs->m_priorInFlight >= InFlight (tcb, m_pacingGain))
      {
        isQueuing = true;
      }
    
    if (m_isRiskyProbe || isQueuing)
      {
        m_prevProbeTooHigh = false;
        EnterProbeDown (tcb);
      }
    break;
  // Drain excess data from the queue
  case BbrBwPhase::BBR_BW_PROBE_DOWN:
    if (IsTimeToProbe (tcb))
      {
        return;
      }
    if (IsTimeToCruise (tcb))
      {
        EnterProbeCruise ();
      }
    break;
  
  default:
    NS_FATAL_ERROR ("BBR invalid cycle index");
  }
}

void
TcpBbr::EnterProbeDown (Ptr<TcpSocketState> tcb)
{
  NS_LOG_FUNCTION (this << tcb);
  ResetCongestionSignals ();
  m_bwProbeUpCount = std::numeric_limits<int>::max ();
  m_roundsSinceProbe = (int) m_uv->GetValue (0, m_bwProbeRandRounds);
  // Randomised wall-clock wait until the next bandwidth probe: 2 s + U(0, 1 s), as in
  // Linux BBRv2 (bw_probe_base_us + bw_probe_rand_us).
  m_bwProbeWait = Seconds (2.0 + m_uv->GetValue (0, 1));
  m_cycleStamp = Simulator::Now ();
  m_ackPhase = BbrAckPhase::BBR_ACK_PROBE_STOPPING;
  m_nextRoundDelivered = m_delivered;
  SetCycleIndex (BbrBwPhase::BBR_BW_PROBE_DOWN);
}

void
TcpBbr::EnterProbeUp (Ptr<TcpSocketState> tcb)
{
  NS_LOG_FUNCTION (this << tcb);
  m_ackPhase = BbrAckPhase::BBR_ACK_PROBE_STARTING;
  m_nextRoundDelivered = m_delivered;
  m_cycleStamp = Simulator::Now ();
  SetCycleIndex (BbrBwPhase::BBR_BW_PROBE_UP);
  RaiseInflightHiSlope (tcb);
}

void
TcpBbr::EnterProbeRefill (Ptr<TcpSocketState> tcb, uint32_t bwProbeUpRounds)
{
  NS_LOG_FUNCTION (this << tcb << bwProbeUpRounds);
  // Reset Lower Bounds
  m_inflightLo = std::numeric_limits<int>::max ();
  m_bwLo = std::numeric_limits<int>::max ();
  m_bwProbeUpRounds = bwProbeUpRounds;
  m_bwProbeUpAcks = 0;
  m_isRiskyProbe = false;
  m_bwProbeSampleOk = 0;
  m_ackPhase = BbrAckPhase::BBR_ACKS_REFILLING;
  m_nextRoundDelivered = m_delivered;
  SetCycleIndex (BbrBwPhase::BBR_BW_PROBE_REFILL);
}

void
TcpBbr::EnterProbeCruise ()
{
  NS_LOG_FUNCTION (this);

  if (m_inflightLo != std::numeric_limits<int>::max ())
    {
      m_inflightLo = std::min (m_inflightLo, m_inflightHi);
    }

  SetCycleIndex (BbrBwPhase::BBR_BW_PROBE_CRUISE);
}

void
TcpBbr::BoundCwndForInflightModel (Ptr<TcpSocketState> tcb)
{
  NS_LOG_FUNCTION (this << tcb);

  uint32_t cap = std::numeric_limits<int>::max ();
  if (m_state == BbrMode_t::BBR_PROBE_BW && m_cycleIndex != BbrBwPhase::BBR_BW_PROBE_CRUISE)
    {
      cap = m_inflightHi;
    }
  else
    {
      if (m_state == BbrMode_t::BBR_PROBE_RTT || (m_state == BbrMode_t::BBR_PROBE_BW && m_cycleIndex == BbrBwPhase::BBR_BW_PROBE_CRUISE))
        {
          cap = InflightWithHeadroom ();
        }
    }

  cap = std::min (cap, m_inflightLo);
  cap = std::max (cap, m_minPipeCwnd);
  tcb->m_cWnd = std::min<uint32_t> (cap, tcb->m_cWnd);
}

void
TcpBbr::UpdateEcn (Ptr<TcpSocketState> tcb, const RateSample * rs)
{
  NS_LOG_FUNCTION (this << tcb << rs);

  if (!m_enableEcn)
    {
      return;
    }

  uint32_t delivered = m_delivered - m_alphaLastDelivered;
  uint32_t deliveredEce = m_deliveredEce - m_alphaLastDeliveredEce;

  if (delivered == 0)
    {
      return;
    }

  double eceRatio = static_cast<double> (deliveredEce) / delivered;
  double alpha = (1 - m_ecnGain) * m_ecnAlpha;
  alpha += m_ecnGain * eceRatio;
  m_ecnAlpha = alpha;

  m_alphaLastDelivered = m_delivered;
  m_alphaLastDeliveredEce = m_deliveredEce;

  CheckEcnTooHighStartup (tcb, rs, eceRatio);
}

void
TcpBbr::CheckEcnTooHighStartup (Ptr<TcpSocketState> tcb, const RateSample * rs, double ratio)
{
  if (m_isPipeFilled || !m_enableEcn)
    {
      return;
    }

  if (ratio > m_ecnThresh)
    {
      m_startupEcnRounds++;
    }
  else
    {
      m_startupEcnRounds = 0;
    }
  
  if (m_startupEcnRounds >= m_fullEcnCount)
    {
      m_isPipeFilled = true;
      m_inflightHi = InFlight(tcb, 1);
      m_phaseTrace (m_state, m_cycleIndex, m_inflightHi);
    }
}

uint32_t
TcpBbr::GetSsThresh (Ptr<const TcpSocketState> tcb, uint32_t bytesInFlight)
{
  NS_LOG_FUNCTION (this << tcb << bytesInFlight);
  SaveCwnd (tcb);
  // TcpSocketBase sets cwnd = ssThresh when fast recovery ends. Returning the cwnd saved
  // at recovery entry makes that step restore the window, as Linux BBR does. Returning
  // the (unlimited) initial ssThresh instead left cwnd at UINT32_MAX, which then wrapped
  // around in SetCwnd and collapsed to the 4-packet minimum after every recovery.
  return m_priorCwnd;
}

Ptr<TcpCongestionOps>
TcpBbr::Fork (void)
{
  return CopyObject<TcpBbr> (this);
}

} // namespace ns3
