/*
 * AllInOneProfiles (AllInOneProfiles.cpp)
 * Copyright (c) 2026 — Free community study for r/SierraChart.
 *
 * License: PolyForm Noncommercial 1.0.0
 * https://polyformproject.org/licenses/noncommercial/1.0.0/
 *
 * - FREE to download, compile, modify, and use for personal trading.
 * - FREE to share with others under these same non-commercial terms.
 * - NOT FOR SALE: Do not sell, paywall, bundle, or redistribute this
 *   source code or compiled DLL for commercial gain.
 * - Provided "AS IS" with no warranty or support obligation.
 */
#include "sierrachart.h"
#undef max
#undef min
#include <map>
#include <vector>
#include <utility>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>

SCDLLName("AllInOneProfiles")

namespace
{
    constexpr int MAX_SUB_SLICES = 96;

    enum ProfId
    {
        P_PREV_YEAR = 0,
        P_YEAR,
        P_PREV_CTR,
        P_CTR,
        P_PREV_MONTH,
        P_MONTH,
        P_PREV_WEEK,
        P_WEEK,
        P_PREV_DAY,
        P_DAY,
        P_COUNT
    };

    enum VwapId
    {
        V_YEAR = 0,
        V_CTR,
        V_MONTH,
        V_WEEK,
        V_DAY,
        V_COUNT
    };

    struct TickVol { uint64_t AskVol = 0, BidVol = 0; };

    int GetEffectiveBarSpacing(SCStudyInterfaceRef sc, int firstVis, int lastVis)
    {
        int spacing = (int)sc.ChartBarSpacing;
        if (spacing <= 0 && lastVis > firstVis)
        {
            const int dx = sc.BarIndexToXPixelCoordinate(lastVis) - sc.BarIndexToXPixelCoordinate(lastVis - 1);
            if (dx > 0) spacing = dx;
        }
        return std::max(1, spacing);
    }

    struct FlatProfile
    {
        int MinTick = 0, PocTick = 0;
        uint64_t TotalVol = 0, PocVol = 0;
        bool NeedPocRescan = false;
        std::vector<TickVol> Bins;

        void Clear()
        {
            MinTick = PocTick = 0;
            TotalVol = PocVol = 0;
            NeedPocRescan = false;
            Bins.clear();
        }

        bool EnsureTick(int tick)
        {
            if (Bins.empty()) { MinTick = tick; Bins.assign(1, TickVol{}); return true; }
            if (tick < MinTick)
            {
                const int shift = MinTick - tick;
                if (shift > 200000 || (int)Bins.size() + shift > 250000) return false;
                std::vector<TickVol> expanded(Bins.size() + (size_t)shift);
                std::copy(Bins.begin(), Bins.end(), expanded.begin() + shift);
                Bins.swap(expanded);
                MinTick = tick;
                return true;
            }
            const int idx = tick - MinTick;
            if (idx >= (int)Bins.size())
            {
                if (idx > 250000) return false;
                Bins.resize((size_t)idx + 1);
            }
            return true;
        }

        void AddTick(int tick, uint64_t askV, uint64_t bidV)
        {
            const uint64_t tot = askV + bidV;
            if (tot == 0 || !EnsureTick(tick)) return;
            TickVol& tv = Bins[(size_t)(tick - MinTick)];
            tv.AskVol += askV;
            tv.BidVol += bidV;
            TotalVol  += tot;
            const uint64_t rowTot = tv.AskVol + tv.BidVol;
            if (!NeedPocRescan && rowTot > PocVol) { PocVol = rowTot; PocTick = tick; }
        }

        void SubtractTick(int tick, uint64_t askV, uint64_t bidV)
        {
            if (Bins.empty()) return;
            const int idx = tick - MinTick;
            if (idx < 0 || idx >= (int)Bins.size()) return;
            TickVol& tv = Bins[(size_t)idx];
            const uint64_t oldRow = tv.AskVol + tv.BidVol;
            tv.AskVol = (tv.AskVol > askV) ? (tv.AskVol - askV) : 0;
            tv.BidVol = (tv.BidVol > bidV) ? (tv.BidVol - bidV) : 0;
            const uint64_t newRow = tv.AskVol + tv.BidVol;
            const uint64_t rem = (oldRow > newRow) ? (oldRow - newRow) : 0;
            TotalVol = (TotalVol > rem) ? (TotalVol - rem) : 0;
            if (tick == PocTick) NeedPocRescan = true;
        }

        void AddBar(const std::vector<std::pair<int, TickVol>>& v)
        {
            for (const auto& it : v) AddTick(it.first, it.second.AskVol, it.second.BidVol);
        }

        void SubtractBar(const std::vector<std::pair<int, TickVol>>& v)
        {
            for (const auto& it : v) SubtractTick(it.first, it.second.AskVol, it.second.BidVol);
        }

        bool ComputeLevels(double tickSize, double vaPct, double& outPoc, double& outVah, double& outVal)
        {
            if (NeedPocRescan)
            {
                PocVol = 0; PocTick = MinTick;
                for (size_t i = 0; i < Bins.size(); ++i)
                {
                    const uint64_t r = Bins[i].AskVol + Bins[i].BidVol;
                    if (r > PocVol) { PocVol = r; PocTick = MinTick + (int)i; }
                }
                NeedPocRescan = false;
            }
            if (TotalVol == 0 || Bins.empty() || PocVol == 0) return false;
            const int maxIdx = (int)Bins.size() - 1;
            const int pocIdx = PocTick - MinTick;
            if (pocIdx < 0 || pocIdx > maxIdx) return false;

            auto rowVol = [&](int idx) -> uint64_t {
                return (idx < 0 || idx > maxIdx) ? 0 : (Bins[(size_t)idx].AskVol + Bins[(size_t)idx].BidVol);
            };

            const double target = (double)TotalVol * (vaPct / 100.0);
            int lo = pocIdx, hi = pocIdx;
            double acc = (double)rowVol(pocIdx);
            while (acc < target && (lo > 0 || hi < maxIdx))
            {
                int upN = 0, dnN = 0;
                uint64_t upV = 0, dnV = 0;
                if (hi + 1 <= maxIdx) { upV += rowVol(hi + 1); upN = 1; }
                if (hi + 2 <= maxIdx) { upV += rowVol(hi + 2); upN = 2; }
                if (lo - 1 >= 0)      { dnV += rowVol(lo - 1); dnN = 1; }
                if (lo - 2 >= 0)      { dnV += rowVol(lo - 2); dnN = 2; }

                if (upN > 0 && dnN > 0 && upV == dnV)        { hi += upN; lo -= dnN; acc += (double)(upV + dnV); }
                else if (upN > 0 && (dnN == 0 || upV > dnV)) { hi += upN; acc += (double)upV; }
                else if (dnN > 0)                            { lo -= dnN; acc += (double)dnV; }
                else break;
            }
            while (hi > pocIdx && rowVol(hi) == 0) --hi;
            while (lo < pocIdx && rowVol(lo) == 0) ++lo;

            outPoc = (double)(MinTick + pocIdx) * tickSize;
            outVah = (double)(MinTick + hi) * tickSize;
            outVal = (double)(MinTick + lo) * tickSize;
            return true;
        }
    };

    struct VwapAccum
    {
        bool HasAnchor = false;
        double Anchor = 0.0, SumV = 0.0, SumDxV = 0.0, SumDx2V = 0.0;

        void Reset() { HasAnchor = false; Anchor = SumV = SumDxV = SumDx2V = 0.0; }

        void AddSample(double price, double vol)
        {
            if (vol <= 0.0) return;
            if (!HasAnchor) { Anchor = price; HasAnchor = true; }
            const double dx = price - Anchor;
            SumV    += vol;
            SumDxV  += dx * vol;
            SumDx2V += dx * dx * vol;
        }

        bool Compute(double& outVwap, double& outSD) const
        {
            if (SumV <= 0.0 || !HasAnchor) return false;
            const double meanDx = SumDxV / SumV;
            outVwap = Anchor + meanDx;
            double var = (SumDx2V / SumV) - (meanDx * meanDx);
            outSD = (var > 0.0) ? std::sqrt(var) : 0.0;
            return true;
        }
    };

    struct BarVwapSD     { float Vwap = 0.0f, SD = 0.0f; bool Valid = false; int PeriodId = 0; };
    struct SubVwapPt     { float Frac = 0.0f, Vwap = 0.0f, SD = 0.0f; };
    struct BarSubVwap    { bool Built = false; int PeriodId = 0; std::vector<SubVwapPt> Pts; };
    struct SlotSample    { bool Set = false; SubVwapPt Pt; };
    struct BarDevLevels  { float Poc = 0.0f, Vah = 0.0f, Val = 0.0f; bool Valid = false; };
    struct BarDeltaStats { int64_t NetDelta = 0, MinDelta = 0, MaxDelta = 0; bool Valid = false; };
    struct DeltaBox      { int xL = 0, yT = 0, xR = 0, yB = 0; };

    struct BarTickMeta
    {
        VwapAccum StartAcc[V_COUNT];
        bool InVwap[V_COUNT] = { false, false, false, false, false };
        int PeriodId[V_COUNT] = { 0, 0, 0, 0, 0 };
        bool Valid = false;
    };

    struct ProfileLevels
    {
        bool HasLevels = false;
        double Vwap = 0.0, SD = 0.0, Poc = 0.0, Vah = 0.0, Val = 0.0;
        void Reset() { HasLevels = false; Vwap = SD = Poc = Vah = Val = 0.0; }
    };

    struct ProfilePalette
    {
        uint32_t BuyCol = 0, SellCol = 0, EdgeCol = 0;
        uint32_t VwapCol = 0, PocCol = 0, VaCol = 0, LblCol = 0;
    };

    struct RightTag { int yTarget = 0, yDraw = 0; SCString text; uint32_t col = 0; };

    struct SettlementRecord
    {
        int DateKey = 0, StartBar = -1;
        SCDateTime NextSessionOpen;
        double SettPrice = 0.0, High = 0.0, Low = 0.0;
        bool HasRange = false, IsEarlyClose = false;
    };

    struct HtfCandle
    {
        SCDateTime PeriodStart;
        int StartBar = -1, EndBar = -1;
        double Open = 0.0;
        double BaseHigh = -1e18, BaseLow = 1e18; // Finalized bars H/L
        double High = -1e18, Low = 1e18, Close = 0.0;
    };

    struct RenderConfig
    {
        // General Layout
        int DeltaColorMode          = 0;
        int ProfileLayout           = 0; // 0=All Right (Macro->Micro), 1=All Right (Micro->Macro), 2=Split Left & Right
        int ProfScaleMode           = 0; // 0=Full Profile Max (Stable Width), 1=Visible Range Max
        int ProfWidthPx             = 60;
        int ProfGapPx               = 6;
        int GroupGapPx              = 12;
        int LeftMarginPx            = 10;
        int RightMarginPx           = 150;
        int CurrProfOpacity         = 60;
        int PrevProfOpacity         = 46;
        uint32_t ChartBg            = RGB(0, 0, 0);
        double TickSize             = 0.25;
        int PriceDecimals           = 2;

        // Per-profile palettes (populated directly from Subgraphs tab color pickers)
        ProfilePalette Pals[P_COUNT];

        // 10 Profiles On/Off + Level Mode (0=Profile Only, 1=Extend Full Chart, 2=Developing, 3=Off)
        int ShowProf[P_COUNT]       = { 1,1,0,1,0,1,1,1,1,1 };
        int LevelMode[P_COUNT]      = { 0,0,0,0,0,0,0,0,0,0 };
        int HideCurrentMonthProfile = 0;

        // 5 VWAP & SD Toggles (Year, Contract, Month, Week, Day)
        int ShowVwap[V_COUNT] = { 1, 1, 1, 1, 1 };
        int ShowSD[V_COUNT]   = { 1, 1, 0, 0, 0 };

        // Day Dividers
        int ShowDividerLine      = 0;
        uint32_t DayDividerColor = RGB(115, 120, 138);

        // VWAP & SD Style
        int MacroSDCount      = 5;
        int MacroSDOpacity    = 58;
        int MacroSDStyle      = 2; // 0=Dotted, 1=Dashed, 2=Solid
        int ShowMacroSDLabels = 0;
        int UseSubBarVwap     = 1;

        // HTF Candle Outlines (Daily, Weekly, Monthly)
        int ShowDayCandles      = 1;
        int ShowWeekCandles     = 1;
        int ShowMonthCandles    = 1;
        int HtfColorMode        = 0; // 0=Bull/Bear Green-Red, 1=Timeframe Color
        uint32_t HtfBullColor   = RGB(45, 255, 130);
        uint32_t HtfBearColor   = RGB(255, 92, 92);
        int DayCandleOpacity    = 78;
        int WeekCandleOpacity   = 74;
        int MonthCandleOpacity  = 68;
        int WeekCandleStyle     = 2; // 0=Solid, 1=Dashed, 2=Dotted (finer dashes)
        int MonthCandleStyle    = 1; // 0=Solid, 1=Dashed (thicker dashes), 2=Dotted

        // 480m Clusters, Auto-Candles, O/C Dots & Delta Readouts
        int PriceDisplayMode    = 0; // 0=Auto, 1=Candles, 2=Clusters, 3=Gold Line, 4=Off
        int ClusterMinSpacingPx = 45; // Candles when bar spacing <= 45, Clusters when > 45
        uint32_t ClusterBuyCol  = RGB(18, 175, 78);
        uint32_t ClusterSellCol = RGB(202, 46, 46);
        int ClusterScaleMode    = 0;
        int ClusterVolColorMode = 0;
        int ClusterWidthPct     = 85;
        uint32_t ClusterSpine   = RGB(135, 140, 150);
        int ClusterOCStyle      = 0;
        int ClusterOCRadius     = 2;
        uint32_t ClusterOCCol   = RGB(255, 255, 255);
        int ShowBarNetDelta     = 1;
        int ShowBarMinMaxDelta  = 1;
        int DeltaMinSpacingPx   = 24;
        int ClusterFontPx       = 7;
        int DeltaTopOffsetPx    = 6;
        int DeltaRowGapPx       = 2;
        int DeltaHorizGapPx     = 6;
        uint32_t PriceLineColor = RGB(224, 174, 34);
        int PriceLineWidth      = 2;

        // Settlement, Current Price & Labels
        int ShowSettlement          = 1;
        int UseExchangeSett         = 1;
        uint32_t SettColor          = RGB(185, 45, 168);
        uint32_t SettRangeColor     = RGB(185, 45, 168);
        int SettLineStyle           = 0; // Solid
        int SettLineWidth           = 2;
        int ShowSettRange           = 1;
        int SettRangeOpacity        = 58;
        int SettRangeStyle          = 0; // Solid (1px thin)
        int ShowCurrPriceLine       = 1;
        uint32_t CurrPriceColor     = RGB(224, 182, 36);
        int CurrPriceStyle          = 2;
        int ShowRightLabels         = 1;
        int RightLabelShiftPx       = 8;
        int FontSizePx              = 8;
        int ShowProfileBottomLabels = 1;
        int ProfileLabelFontPx      = 7;
    };

    struct AllInOneState
    {
        FlatProfile   Prof[P_COUNT];
        ProfileLevels Lvl[P_COUNT];
        std::vector<BarDevLevels> DevSeries[P_COUNT];

        VwapAccum                VwapAcc[V_COUNT];
        SCDateTime               CurVwapPeriodStart[V_COUNT];
        int                      CurVwapPeriodId[V_COUNT] = { 0, 0, 0, 0, 0 };
        std::vector<BarVwapSD>   VwapSeries[V_COUNT];
        std::vector<BarSubVwap>  VwapSub[V_COUNT];

        std::vector<HtfCandle> DayCandles, WeekCandles, MonthCandles;
        std::vector<SettlementRecord> Settlements;
        std::vector<BarTickMeta>      BarMeta;
        std::vector<BarDeltaStats>    BarDeltas;
        std::vector<uint8_t>          BarTickBuilt;

        std::vector<std::pair<int, TickVol>> LiveBarVAP;
        unsigned int LiveProfMask = 0;

        // Incremental live-bar tick state (Delta + Exact Sub-Bar VWAP)
        int        LiveTickBarIdx = -1, LiveCommittedSubCnt = 0;
        bool       LiveDecidedAdj = false, LiveApplyAdj = false, LiveCommittedHas = false;
        bool       LiveTickWantDelta = false, LiveTickWantSubVwap = false;
        int64_t    LiveCommittedCum = 0, LiveCommittedMin = 0, LiveCommittedMax = 0;
        VwapAccum  LiveVwapAcc[V_COUNT];
        SlotSample LiveSlots[V_COUNT][MAX_SUB_SLICES];

        // Incremental live-bar boundary splitter (for 7-day / multi-day .scid charts)
        int        LiveSplitBarIdx = -1, LiveSplitSubCnt = 0;
        bool       LiveSplitDecidedAdj = false, LiveSplitApplyAdj = false, LiveSplitHasDelta = false;
        int64_t    LiveSplitCum = 0, LiveSplitMin = 0, LiveSplitMax = 0;
        std::map<int, TickVol>               LiveSplitCommitted[P_COUNT];
        std::vector<std::pair<int, TickVol>> LiveSplitApplied[P_COUNT];
        VwapAccum  LiveSplitVwapAcc[V_COUNT];
        SCDateTime LiveSplitVwapStart[V_COUNT];
        int        LiveSplitVwapPid[V_COUNT]   = { 0, 0, 0, 0, 0 };
        bool       LiveSplitVwapValid[V_COUNT] = { false, false, false, false, false };

        // Settlement 30s accumulator
        int SettDateKey = 0, LiveSettBarIdx = -1, LiveSettFinalizedDateKey = 0;
        double SettSumV = 0.0, SettSumPV = 0.0, SettHi = -1e18, SettLo = 1e18;
        double ExchangeSettPrice = 0.0;
        SCDateTime LastRefDT;

        // Period start boundaries
        SCDateTime WinStart[P_COUNT];

        SCString LastSymbol;
        double LastTickSize = 0.0;
        int LastFinalizedBar = -1, LiveBarIndex = -1;
        double LastVaPct = 70.0;
        int LastOpenHour = 17, LastOpenMin = 0, LastContractMode = 0;
        int LastHideRollMonthMode = 0, LastKeepHistVwaps = 1;
        int LastUseSubVwap = 1, LastSmoothSlices = 48;
        uint32_t LastDevMask = 0, LastVwapEnabledMask = 0;

        RenderConfig Cfg;

        void ResetLiveSplitCache()
        {
            LiveSplitBarIdx = -1; LiveSplitSubCnt = 0;
            LiveSplitDecidedAdj = LiveSplitApplyAdj = LiveSplitHasDelta = false;
            LiveSplitCum = LiveSplitMin = LiveSplitMax = 0;
            for (int p = 0; p < P_COUNT; ++p)
            {
                LiveSplitCommitted[p].clear();
                LiveSplitApplied[p].clear();
            }
            for (int v = 0; v < V_COUNT; ++v)
            {
                LiveSplitVwapAcc[v].Reset();
                LiveSplitVwapStart[v].Clear();
                LiveSplitVwapPid[v] = 0;
                LiveSplitVwapValid[v] = false;
            }
        }

        void ResetLiveTickOnly()
        {
            LiveTickBarIdx = -1; LiveCommittedSubCnt = 0;
            LiveDecidedAdj = LiveApplyAdj = LiveCommittedHas = false;
            LiveTickWantDelta = LiveTickWantSubVwap = false;
            LiveCommittedCum = LiveCommittedMin = LiveCommittedMax = 0;
            for (int v = 0; v < V_COUNT; ++v)
            {
                LiveVwapAcc[v].Reset();
                for (int s = 0; s < MAX_SUB_SLICES; ++s) LiveSlots[v][s].Set = false;
            }
        }

        void ResetLiveTickCache()
        {
            ResetLiveTickOnly();
            ResetLiveSplitCache();
        }

        void ResetAll()
        {
            for (int p = 0; p < P_COUNT; ++p)
            {
                Prof[p].Clear(); Lvl[p].Reset(); DevSeries[p].clear();
            }
            for (int v = 0; v < V_COUNT; ++v)
            {
                VwapAcc[v].Reset();
                CurVwapPeriodStart[v].Clear();
                CurVwapPeriodId[v] = 0;
                VwapSeries[v].clear(); VwapSub[v].clear();
            }
            DayCandles.clear(); WeekCandles.clear(); MonthCandles.clear();
            Settlements.clear(); BarMeta.clear(); BarDeltas.clear(); BarTickBuilt.clear();
            LiveBarVAP.clear(); LiveProfMask = 0;
            SettDateKey = 0; LiveSettBarIdx = -1; LiveSettFinalizedDateKey = 0;
            SettSumV = SettSumPV = 0.0; SettHi = -1e18; SettLo = 1e18;
            LastRefDT.Clear();
            ResetLiveTickCache();
            LastFinalizedBar = -1; LiveBarIndex = -1;
        }

        void EnsureArrays(int n)
        {
            const size_t sz = (size_t)std::max(0, n);
            for (int p = 0; p < P_COUNT; ++p)
                if (DevSeries[p].size() < sz) DevSeries[p].resize(sz);
            for (int v = 0; v < V_COUNT; ++v)
            {
                if (VwapSeries[v].size() < sz) VwapSeries[v].resize(sz);
                if (VwapSub[v].size()    < sz) VwapSub[v].resize(sz);
            }
            if (BarMeta.size()      < sz) BarMeta.resize(sz);
            if (BarDeltas.size()    < sz) BarDeltas.resize(sz);
            if (BarTickBuilt.size() < sz) BarTickBuilt.resize(sz, 0);
        }
    };

    inline int ColorR(uint32_t c) { return (int)(c & 0xFF); }
    inline int ColorG(uint32_t c) { return (int)((c >> 8) & 0xFF); }
    inline int ColorB(uint32_t c) { return (int)((c >> 16) & 0xFF); }

    inline uint32_t BlendRGB(uint32_t fg, uint32_t bg, double a)
    {
        if (a < 0.0) a = 0.0;
        if (a > 1.0) a = 1.0;
        const double inv = 1.0 - a;
        auto cl = [](int v) { return (v < 0) ? 0 : (v > 255 ? 255 : v); };
        return RGB(
            cl((int)(ColorR(fg) * a + ColorR(bg) * inv + 0.5)),
            cl((int)(ColorG(fg) * a + ColorG(bg) * inv + 0.5)),
            cl((int)(ColorB(fg) * a + ColorB(bg) * inv + 0.5))
        );
    }

    double GetPxPerPoint(HDC hdc)
    {
        if (hdc != nullptr) { const int ly = ::GetDeviceCaps(hdc, LOGPIXELSY); if (ly > 0) return (double)ly / 72.0; }
        return 96.0 / 72.0;
    }

    int GetDecimalsFromTickSize(double tickSize)
    {
        if (tickSize <= 0.0) return 2;
        int dec = 0; double t = tickSize;
        while (dec < 6 && std::fabs(t - std::round(t)) > 1e-6) { t *= 10.0; ++dec; }
        return dec;
    }

    bool IsLeapYear(int y) { return (y % 4 == 0 && y % 100 != 0) || (y % 400 == 0); }

    int DaysInMonth(int y, int m)
    {
        static const int dm[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
        return (m == 2 && IsLeapYear(y)) ? 29 : dm[m - 1];
    }

    void ShiftDays(int& y, int& m, int& d, int delta)
    {
        while (delta < 0) { --d; if (d < 1) { --m; if (m < 1) { m = 12; --y; } d = DaysInMonth(y, m); } ++delta; }
        while (delta > 0) { ++d; if (d > DaysInMonth(y, m)) { d = 1; ++m; if (m > 12) { m = 1; ++y; } } --delta; }
    }

    int DayOfWeek(int y, int m, int d)
    {
        static const int t[] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
        if (m < 3) y -= 1;
        return (y + y / 4 - y / 100 + y / 400 + t[m - 1] + d) % 7;
    }

    int ThirdFridayDay(int y, int m)
    {
        return 1 + ((5 - DayOfWeek(y, m, 1) + 7) % 7) + 14;
    }

    SCDateTime GetDailySessionStart(const SCDateTime& barDT, int openH, int openM)
    {
        int y = barDT.GetYear(), m = barDT.GetMonth(), d = barDT.GetDay();
        SCDateTime todayOpen; todayOpen.SetDateTimeYMDHMS(y, m, d, openH, openM, 0);
        if (barDT < todayOpen) { ShiftDays(y, m, d, -1); todayOpen.SetDateTimeYMDHMS(y, m, d, openH, openM, 0); }
        return todayOpen;
    }

    void ComputeYearWindow(const SCDateTime& refDT, int openH, int openM, SCDateTime& outCurr, SCDateTime& outPrev)
    {
        int y = refDT.GetYear();
        SCDateTime nextY; nextY.SetDateTimeYMDHMS(y, 12, 31, openH, openM, 0);
        if (refDT >= nextY) ++y;
        outCurr.SetDateTimeYMDHMS(y - 1, 12, 31, openH, openM, 0);
        outPrev.SetDateTimeYMDHMS(y - 2, 12, 31, openH, openM, 0);
    }

    SCDateTime GetQuarterRollAnchor(int expY, int expM, int mode, int openH, int openM)
    {
        int y = expY, m = expM, d = ThirdFridayDay(expY, expM);
        if (mode == 0)      ShiftDays(y, m, d, -5);
        else if (mode == 1) ShiftDays(y, m, d, -9);
        SCDateTime dt; dt.SetDateTimeYMDHMS(y, m, d, openH, openM, 0);
        return dt;
    }

    void ComputeContractWindow(const SCDateTime& refDT, int mode, int openH, int openM, SCDateTime& outCurr, SCDateTime& outPrev)
    {
        SCDateTime earliest; earliest.SetDateTimeYMDHMS(1900, 1, 1, 0, 0, 0);
        if (mode == 3) { outCurr = outPrev = earliest; return; }
        static const int qMonths[4] = { 3, 6, 9, 12 };
        const int refY = refDT.GetYear();
        SCDateTime anchors[16];
        int nAnchors = 0;
        for (int y = refY - 2; y <= refY + 1; ++y)
            for (int k = 0; k < 4; ++k)
                anchors[nAnchors++] = GetQuarterRollAnchor(y, qMonths[k], mode, openH, openM);
        int currIdx = -1;
        for (int i = 0; i < nAnchors; ++i) { if (anchors[i] <= refDT) currIdx = i; else break; }
        if (currIdx < 0) { outCurr = outPrev = earliest; return; }
        outCurr = anchors[currIdx];
        outPrev = (currIdx > 0) ? anchors[currIdx - 1] : earliest;
    }

    void GetTradingMonthYM(const SCDateTime& refDT, int openH, int openM, int& outY, int& outM)
    {
        int y = refDT.GetYear(), m = refDT.GetMonth();
        SCDateTime nextB; nextB.SetDateTimeYMDHMS(y, m, DaysInMonth(y, m), openH, openM, 0);
        if (refDT >= nextB) { ++m; if (m > 12) { m = 1; ++y; } }
        outY = y; outM = m;
    }

    // hideMode: 0=Hide After Rollover in Mar/Jun/Sep/Dec, 1=Hide Entire Roll Month, 2=Off
    bool IsMonthSkewedByRollover(const SCDateTime& barDT, int contractMode, int openH, int openM, int hideMode)
    {
        if (hideMode == 2 || contractMode == 3) return false;
        int y = 0, m = 0;
        GetTradingMonthYM(barDT, openH, openM, y, m);
        if (m != 3 && m != 6 && m != 9 && m != 12) return false;
        if (hideMode == 1) return true;
        const SCDateTime rollAnchor = GetQuarterRollAnchor(y, m, contractMode, openH, openM);
        return (barDT >= rollAnchor);
    }

    void ComputeMonthWindow(const SCDateTime& refDT, int openH, int openM, SCDateTime& outCurr, SCDateTime& outPrev)
    {
        int y = 0, m = 0;
        GetTradingMonthYM(refDT, openH, openM, y, m);
        int p1y = y, p1m = m - 1; if (p1m < 1) { p1m = 12; --p1y; }
        outCurr.SetDateTimeYMDHMS(p1y, p1m, DaysInMonth(p1y, p1m), openH, openM, 0);
        int p2y = p1y, p2m = p1m - 1; if (p2m < 1) { p2m = 12; --p2y; }
        outPrev.SetDateTimeYMDHMS(p2y, p2m, DaysInMonth(p2y, p2m), openH, openM, 0);
    }

    void ComputeWeekWindow(const SCDateTime& refDT, int openH, int openM, SCDateTime& outCurr, SCDateTime& outPrev)
    {
        int y = refDT.GetYear(), m = refDT.GetMonth(), d = refDT.GetDay();
        ShiftDays(y, m, d, -DayOfWeek(y, m, d));
        SCDateTime sunDT; sunDT.SetDateTimeYMDHMS(y, m, d, openH, openM, 0);
        if (refDT < sunDT) { ShiftDays(y, m, d, -7); sunDT.SetDateTimeYMDHMS(y, m, d, openH, openM, 0); }
        outCurr = sunDT;
        ShiftDays(y, m, d, -7);
        outPrev.SetDateTimeYMDHMS(y, m, d, openH, openM, 0);
    }

    // =========================================================================
    // Prior-Contract Continuous Futures .scid Reader (Read-Only, Non-Locking)
    // Used ONLY when sc.ReadIntradayFileRecordForBarIndexAndSubIndex returns no
    // data on older rolled contracts (e.g. ESZ26/ESU26 on an ESH27 [C][M] chart).
    // =========================================================================
#pragma pack(push, 1)
    struct ScidHeaderDisk
    {
        char     Magic[4];
        uint32_t HeaderSize;
        uint32_t RecordSize;
        uint16_t Version;
        uint16_t Unused1;
        uint32_t UtcStartIndex;
        char     Reserve[36];
    };

    struct ScidDiskRec
    {
        int64_t  DateTimeUs;
        float    Open;
        float    High;
        float    Low;
        float    Close;
        uint32_t NumTrades;
        uint32_t TotalVolume;
        uint32_t BidVolume;
        uint32_t AskVolume;
    };
#pragma pack(pop)
    static_assert(sizeof(ScidHeaderDisk) == 56, "ScidHeaderDisk must be 56 bytes");
    static_assert(sizeof(ScidDiskRec)    == 40, "ScidDiskRec must be 40 bytes");

    inline int64_t ChartDTToScidUs(SCStudyInterfaceRef sc, const SCDateTime& chartDT)
    {
        const SCDateTime utcDT = sc.ConvertDateTimeFromChartTimeZone(chartDT, TIMEZONE_UTC);
        return (int64_t)std::llround(utcDT.GetAsDouble() * 86400000000.0);
    }

    inline void GetBarScidTimeBounds(SCStudyInterfaceRef sc, int barIdx, int64_t& outStartUs, int64_t& outUpperUs)
    {
        const SCDateTime barStart = sc.BaseDateTimeIn[barIdx];
        outStartUs = ChartDTToScidUs(sc, barStart);
        int64_t upperUs = (barIdx + 1 < sc.ArraySize)
            ? (ChartDTToScidUs(sc, sc.BaseDateTimeIn[barIdx + 1]) - 1LL)
            : (outStartUs + 86400000000LL);
        if (upperUs < outStartUs) upperUs = outStartUs;
        const SCDateTime endDT = sc.GetEndingDateTimeForBarIndex(barIdx);
        if (endDT > barStart)
        {
            const int64_t endUs = ChartDTToScidUs(sc, endDT) + 999999LL;
            if (endUs < upperUs) upperUs = endUs;
        }
        outUpperUs = upperUs;
    }

    int FuturesMonthCodeToNum(char ch)
    {
        const char u = (ch >= 'a' && ch <= 'z') ? (char)(ch - 'a' + 'A') : ch;
        switch (u)
        {
            case 'F': return 1;  case 'G': return 2;  case 'H': return 3;  case 'J': return 4;
            case 'K': return 5;  case 'M': return 6;  case 'N': return 7;  case 'Q': return 8;
            case 'U': return 9;  case 'V': return 10; case 'X': return 11; case 'Z': return 12;
            default:  return 0;
        }
    }

    inline bool IsAsciiDigit(char c) { return c >= '0' && c <= '9'; }

    bool EqualIgnoreCase(const std::string& a, const std::string& b)
    {
        if (a.size() != b.size()) return false;
        for (size_t i = 0; i < a.size(); ++i)
        {
            char ca = a[i], cb = b[i];
            if (ca >= 'a' && ca <= 'z') ca = (char)(ca - 'a' + 'A');
            if (cb >= 'a' && cb <= 'z') cb = (char)(cb - 'a' + 'A');
            if (ca != cb) return false;
        }
        return true;
    }

    struct FuturesSymPattern
    {
        bool Valid = false;
        int  Style = 0; // 1=<ROOT><M><YY><SUF>, 2=<ROOT><M><YYYY><SUF>, 3=<ROOT>-<YYYYMM><SUF>
        std::string Root, Suffix;
    };

    FuturesSymPattern ParseFuturesSymbol(const char* rawSym)
    {
        FuturesSymPattern pat;
        if (!rawSym || !rawSym[0]) return pat;
        std::string s(rawSym);
        const size_t br = s.find(" [");
        if (br != std::string::npos) s.resize(br);
        while (!s.empty() && s.back() == ' ') s.pop_back();
        if (s.size() < 4) return pat;

        // Format 3: <ROOT>-<YYYYMM><SUFFIX> (e.g. ES-202703-CME)
        for (size_t i = 1; i + 7 <= s.size(); ++i)
        {
            if (s[i] == '-' && IsAsciiDigit(s[i + 1]) && IsAsciiDigit(s[i + 2]) && IsAsciiDigit(s[i + 3])
                && IsAsciiDigit(s[i + 4]) && IsAsciiDigit(s[i + 5]) && IsAsciiDigit(s[i + 6])
                && (i + 7 == s.size() || s[i + 7] == '-' || s[i + 7] == '_'))
            {
                const int mm = (s[i + 5] - '0') * 10 + (s[i + 6] - '0');
                if (mm >= 1 && mm <= 12)
                {
                    pat.Valid  = true;
                    pat.Style  = 3;
                    pat.Root   = s.substr(0, i + 1);
                    pat.Suffix = s.substr(i + 7);
                    return pat;
                }
            }
        }

        // Format 1 / 2: <ROOT><M><YY|YYYY><SUFFIX> (e.g. ESH27-CME, MESH27-CME, 6EH27-CME, ESH27_FUT_CME, F.US.EPH27)
        size_t sep = s.find_first_of("-_");
        std::string base   = (sep == std::string::npos) ? s : s.substr(0, sep);
        std::string suffix = (sep == std::string::npos) ? std::string() : s.substr(sep);

        if (base.size() >= 6
            && IsAsciiDigit(base[base.size() - 4]) && IsAsciiDigit(base[base.size() - 3])
            && IsAsciiDigit(base[base.size() - 2]) && IsAsciiDigit(base[base.size() - 1])
            && FuturesMonthCodeToNum(base[base.size() - 5]) > 0)
        {
            pat.Valid  = true;
            pat.Style  = 2;
            pat.Root   = base.substr(0, base.size() - 5);
            pat.Suffix = suffix;
            return pat;
        }
        if (base.size() >= 4
            && IsAsciiDigit(base[base.size() - 2]) && IsAsciiDigit(base[base.size() - 1])
            && FuturesMonthCodeToNum(base[base.size() - 3]) > 0)
        {
            pat.Valid  = true;
            pat.Style  = 1;
            pat.Root   = base.substr(0, base.size() - 3);
            pat.Suffix = suffix;
            return pat;
        }
        return pat;
    }

    bool MatchScidContractFilename(const std::string& fname, const FuturesSymPattern& pat, int& outOrderKey)
    {
        outOrderKey = 0;
        if (!pat.Valid || fname.size() <= 5) return false;
        if (!EqualIgnoreCase(fname.substr(fname.size() - 5), ".scid")) return false;
        const std::string stem = fname.substr(0, fname.size() - 5);
        const size_t needMid = (pat.Style == 1) ? 3u : ((pat.Style == 2) ? 5u : 6u);
        if (stem.size() != pat.Root.size() + needMid + pat.Suffix.size()) return false;
        if (!EqualIgnoreCase(stem.substr(0, pat.Root.size()), pat.Root)) return false;
        if (!pat.Suffix.empty() && !EqualIgnoreCase(stem.substr(stem.size() - pat.Suffix.size()), pat.Suffix)) return false;

        const std::string mid = stem.substr(pat.Root.size(), needMid);
        if (pat.Style == 1)
        {
            const int m = FuturesMonthCodeToNum(mid[0]);
            if (m <= 0 || !IsAsciiDigit(mid[1]) || !IsAsciiDigit(mid[2])) return false;
            const int yy = (mid[1] - '0') * 10 + (mid[2] - '0');
            outOrderKey = (2000 + yy) * 100 + m;
            return true;
        }
        if (pat.Style == 2)
        {
            const int m = FuturesMonthCodeToNum(mid[0]);
            if (m <= 0 || !IsAsciiDigit(mid[1]) || !IsAsciiDigit(mid[2]) || !IsAsciiDigit(mid[3]) || !IsAsciiDigit(mid[4])) return false;
            const int yyyy = (mid[1] - '0') * 1000 + (mid[2] - '0') * 100 + (mid[3] - '0') * 10 + (mid[4] - '0');
            outOrderKey = yyyy * 100 + m;
            return true;
        }
        for (char c : mid) if (!IsAsciiDigit(c)) return false;
        const int yyyy = (mid[0] - '0') * 1000 + (mid[1] - '0') * 100 + (mid[2] - '0') * 10 + (mid[3] - '0');
        const int mm   = (mid[4] - '0') * 10 + (mid[5] - '0');
        if (mm < 1 || mm > 12) return false;
        outOrderKey = yyyy * 100 + mm;
        return true;
    }

    struct ScidFileInfo
    {
        HANDLE   Handle     = INVALID_HANDLE_VALUE;
        uint32_t HeaderSize = 56;
        int64_t  NumRecords = 0;
        int64_t  FirstUs    = 0;
        int64_t  LastUs     = 0;
        int      OrderKey   = 0;
        std::string Name;
    };

    struct ScidResolvedBar
    {
        bool    Valid       = false;
        int     FileIdx     = -1;
        int64_t StartRec    = 0;
        int64_t EndRec      = 0;
        int64_t BarStartUs  = 0;
        int64_t BarUpperUs  = 0;
        double  PriceOffset = 0.0;
    };

    class ScidArchive
    {
    public:
        std::vector<ScidFileInfo> Files;
        bool Initialized   = false;
        int  LastFileIdx   = -1;
        double LastOffset  = 0.0;
        bool HasLastOffset = false;
        std::map<int, ScidResolvedBar> BarCache;

        ~ScidArchive() { CloseAll(); }

        void CloseAll()
        {
            for (auto& f : Files)
            {
                if (f.Handle != INVALID_HANDLE_VALUE)
                {
                    ::CloseHandle(f.Handle);
                    f.Handle = INVALID_HANDLE_VALUE;
                }
            }
            Files.clear();
            BarCache.clear();
            Initialized = false;
            LastFileIdx = -1;
            LastOffset  = 0.0;
            HasLastOffset = false;
        }

        static bool ReadRecordAt(const ScidFileInfo& sf, int64_t recIdx, ScidDiskRec& out)
        {
            if (sf.Handle == INVALID_HANDLE_VALUE || recIdx < 0 || recIdx >= sf.NumRecords) return false;
            LARGE_INTEGER pos;
            pos.QuadPart = (LONGLONG)sf.HeaderSize + (LONGLONG)recIdx * (LONGLONG)sizeof(ScidDiskRec);
            if (!::SetFilePointerEx(sf.Handle, pos, nullptr, FILE_BEGIN)) return false;
            DWORD bytesRead = 0;
            return (::ReadFile(sf.Handle, &out, (DWORD)sizeof(ScidDiskRec), &bytesRead, nullptr) != 0)
                && (bytesRead == (DWORD)sizeof(ScidDiskRec));
        }

        static int64_t LowerBoundUs(const ScidFileInfo& sf, int64_t targetUs, int64_t lo, int64_t hi)
        {
            if (lo < 0) lo = 0;
            if (hi > sf.NumRecords) hi = sf.NumRecords;
            ScidDiskRec rec;
            while (lo < hi)
            {
                const int64_t mid = lo + (hi - lo) / 2;
                if (!ReadRecordAt(sf, mid, rec) || rec.DateTimeUs >= targetUs)
                    hi = mid;
                else
                    lo = mid + 1;
            }
            return lo;
        }

        static double SumVolumeRange(const ScidFileInfo& sf, int64_t sRec, int64_t eRec)
        {
            if (sf.Handle == INVALID_HANDLE_VALUE || eRec <= sRec) return 0.0;
            LARGE_INTEGER pos;
            pos.QuadPart = (LONGLONG)sf.HeaderSize + (LONGLONG)sRec * (LONGLONG)sizeof(ScidDiskRec);
            if (!::SetFilePointerEx(sf.Handle, pos, nullptr, FILE_BEGIN)) return 0.0;

            static constexpr int CHUNK_RECS = 1024;
            ScidDiskRec buf[CHUNK_RECS];
            double totalV = 0.0;
            int64_t rem = eRec - sRec;
            while (rem > 0)
            {
                const int want = (int)std::min<int64_t>((int64_t)CHUNK_RECS, rem);
                DWORD br = 0;
                if (!::ReadFile(sf.Handle, buf, (DWORD)(want * (int)sizeof(ScidDiskRec)), &br, nullptr) || br < (DWORD)sizeof(ScidDiskRec))
                    break;
                const int got = (int)(br / (DWORD)sizeof(ScidDiskRec));
                for (int i = 0; i < got; ++i)
                {
                    const uint32_t v = (buf[i].TotalVolume > 0) ? buf[i].TotalVolume : (buf[i].AskVolume + buf[i].BidVolume);
                    totalV += (double)v;
                }
                rem -= got;
                if (got < want) break;
            }
            return totalV;
        }

        void TryOpenFile(const std::string& fullPath, const std::string& fname, int orderKey)
        {
            for (const auto& existing : Files)
                if (EqualIgnoreCase(existing.Name, fname)) return;

            HANDLE h = ::CreateFileA(fullPath.c_str(), GENERIC_READ,
                                     FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                     nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (h == INVALID_HANDLE_VALUE) return;

            ScidHeaderDisk hdr;
            DWORD br = 0;
            LARGE_INTEGER fsz;
            if (!::ReadFile(h, &hdr, (DWORD)sizeof(hdr), &br, nullptr) || br != (DWORD)sizeof(hdr)
                || std::memcmp(hdr.Magic, "SCID", 4) != 0
                || hdr.HeaderSize < 56 || hdr.HeaderSize > 4096
                || hdr.RecordSize != (uint32_t)sizeof(ScidDiskRec)
                || !::GetFileSizeEx(h, &fsz)
                || fsz.QuadPart < (LONGLONG)hdr.HeaderSize + (LONGLONG)sizeof(ScidDiskRec))
            {
                ::CloseHandle(h);
                return;
            }

            ScidFileInfo sf;
            sf.Handle     = h;
            sf.HeaderSize = hdr.HeaderSize;
            sf.NumRecords = (int64_t)((fsz.QuadPart - (LONGLONG)hdr.HeaderSize) / (LONGLONG)sizeof(ScidDiskRec));
            sf.OrderKey   = orderKey;
            sf.Name       = fname;

            ScidDiskRec rFirst, rLast;
            if (sf.NumRecords <= 0 || !ReadRecordAt(sf, 0, rFirst) || !ReadRecordAt(sf, sf.NumRecords - 1, rLast))
            {
                ::CloseHandle(h);
                return;
            }
            sf.FirstUs = rFirst.DateTimeUs;
            sf.LastUs  = rLast.DateTimeUs;
            Files.push_back(sf);
        }

        void EnsureOpened(SCStudyInterfaceRef sc)
        {
            if (Initialized) return;
            Initialized = true;

            SCString folder = sc.DataFilesFolder();
            const char* folderCStr = folder.GetChars();
            if (!folderCStr || !folderCStr[0]) return;
            std::string dir(folderCStr);
            if (dir.back() != '\\' && dir.back() != '/') dir.push_back('\\');

            const FuturesSymPattern pat = ParseFuturesSymbol(sc.Symbol.GetChars());
            if (pat.Valid)
            {
                const std::string mask = dir + pat.Root + "*" + pat.Suffix + ".scid";
                WIN32_FIND_DATAA fd;
                HANDLE hf = ::FindFirstFileA(mask.c_str(), &fd);
                if (hf != INVALID_HANDLE_VALUE)
                {
                    do
                    {
                        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
                        std::string fname(fd.cFileName);
                        int orderKey = 0;
                        if (MatchScidContractFilename(fname, pat, orderKey))
                            TryOpenFile(dir + fname, fname, orderKey);
                    } while (::FindNextFileA(hf, &fd));
                    ::FindClose(hf);
                }
            }

            // Always include the chart's own symbol .scid as well
            std::string ownSym(sc.Symbol.GetChars());
            const size_t br = ownSym.find(" [");
            if (br != std::string::npos) ownSym.resize(br);
            while (!ownSym.empty() && ownSym.back() == ' ') ownSym.pop_back();
            if (!ownSym.empty())
            {
                const std::string ownFile = ownSym + ".scid";
                TryOpenFile(dir + ownFile, ownFile, 999999);
            }

            std::sort(Files.begin(), Files.end(), [](const ScidFileInfo& a, const ScidFileInfo& b) {
                return a.OrderKey < b.OrderKey;
            });
        }

        bool ResolveBar(SCStudyInterfaceRef sc, int barIdx, double tickSize, ScidResolvedBar& out)
        {
            auto itC = BarCache.find(barIdx);
            if (itC != BarCache.end()) { out = itC->second; return out.Valid; }

            out = ScidResolvedBar{};
            EnsureOpened(sc);
            if (Files.empty()) { BarCache[barIdx] = out; return false; }

            int64_t barStartUs = 0, barUpperUs = 0;
            GetBarScidTimeBounds(sc, barIdx, barStartUs, barUpperUs);

            const double chartOpen  = (double)sc.Open[barIdx];
            const double chartClose = (double)sc.Close[barIdx];
            const double chartMove  = chartClose - chartOpen;
            const double chartVol   = std::max(0.0, (double)sc.Volume[barIdx]);
            const double tolTight   = std::max(1.0 * tickSize, 1e-4);
            const double tolLoose   = std::max(2.5 * tickSize, 1e-4);

            // Fast path: reuse last matched contract when its unique back-adjustment offset & move both match
            if (LastFileIdx >= 0 && LastFileIdx < (int)Files.size() && HasLastOffset && std::fabs(LastOffset) > tolLoose)
            {
                const ScidFileInfo& sf = Files[(size_t)LastFileIdx];
                if (sf.FirstUs <= barUpperUs && sf.LastUs >= barStartUs)
                {
                    const int64_t sRec = LowerBoundUs(sf, barStartUs, 0, sf.NumRecords);
                    const int64_t eRec = LowerBoundUs(sf, barUpperUs + 1LL, sRec, sf.NumRecords);
                    if (eRec > sRec)
                    {
                        ScidDiskRec rF, rL;
                        if (ReadRecordAt(sf, sRec, rF) && ReadRecordAt(sf, eRec - 1, rL))
                        {
                            const double rawO = (rF.Open > 0.0f && rF.NumTrades > 1) ? (double)rF.Open : (double)rF.Close;
                            const double rawC = (double)rL.Close;
                            if (rawO > 0.0 && rawC > 0.0)
                            {
                                const double rawOff = chartClose - rawC;
                                const double off = (tickSize > 0.0) ? (std::round(rawOff / tickSize) * tickSize) : rawOff;
                                const double dOC = std::fabs((rawC - rawO) - chartMove);
                                if (dOC <= tolTight && std::fabs(off - LastOffset) <= tolTight)
                                {
                                    out = { true, LastFileIdx, sRec, eRec, barStartUs, barUpperUs, off };
                                    BarCache[barIdx] = out;
                                    return true;
                                }
                            }
                        }
                    }
                }
            }

            struct Cand
            {
                int     fileIdx = -1;
                int64_t sRec = 0, eRec = 0, cnt = 0;
                double  diffOC = 1e18, offset = 0.0;
            };
            std::vector<Cand> cands;
            cands.reserve(Files.size());

            double bestDiffOC = 1e18;
            for (int i = 0; i < (int)Files.size(); ++i)
            {
                const ScidFileInfo& sf = Files[(size_t)i];
                if (sf.FirstUs > barUpperUs || sf.LastUs < barStartUs) continue;
                const int64_t sRec = LowerBoundUs(sf, barStartUs, 0, sf.NumRecords);
                const int64_t eRec = LowerBoundUs(sf, barUpperUs + 1LL, sRec, sf.NumRecords);
                const int64_t cnt  = eRec - sRec;
                if (cnt <= 0) continue;

                ScidDiskRec rF, rL;
                if (!ReadRecordAt(sf, sRec, rF) || !ReadRecordAt(sf, eRec - 1, rL)) continue;
                const double rawO = (rF.Open > 0.0f && rF.NumTrades > 1) ? (double)rF.Open : (double)rF.Close;
                const double rawC = (double)rL.Close;
                if (rawO <= 0.0 || rawC <= 0.0) continue;

                const double dOC    = std::fabs((rawC - rawO) - chartMove);
                const double rawOff = chartClose - rawC;
                const double off    = (tickSize > 0.0) ? (std::round(rawOff / tickSize) * tickSize) : rawOff;
                cands.push_back({ i, sRec, eRec, cnt, dOC, off });
                bestDiffOC = std::min(bestDiffOC, dOC);
            }

            if (cands.empty()) { BarCache[barIdx] = out; return false; }

            // Narrow to plausible Open->Close move matches (or all candidates if bar straddled a rollover)
            std::vector<Cand> finalists;
            const double cut = (bestDiffOC <= tolLoose) ? std::max(tolLoose, bestDiffOC + tolTight) : 1e18;
            for (const auto& cd : cands)
                if (cd.diffOC <= cut) finalists.push_back(cd);
            if (finalists.empty()) finalists = cands;

            Cand chosen = finalists[0];
            if (finalists.size() > 1)
            {
                // Exact volume tie-breaker across the 2-3 overlapping contracts (guarantees 100% accuracy on rollover week)
                double bestScore = 1e30;
                for (const auto& cd : finalists)
                {
                    const double sv = SumVolumeRange(Files[(size_t)cd.fileIdx], cd.sRec, cd.eRec);
                    const double volErr = (chartVol > 0.0) ? std::fabs(sv - chartVol) : (-(double)cd.cnt);
                    const double score  = volErr + cd.diffOC * 50.0;
                    if (score < bestScore) { bestScore = score; chosen = cd; }
                }
            }

            LastFileIdx   = chosen.fileIdx;
            LastOffset    = chosen.offset;
            HasLastOffset = true;
            out = { true, chosen.fileIdx, chosen.sRec, chosen.eRec, barStartUs, barUpperUs, chosen.offset };
            BarCache[barIdx] = out;
            return true;
        }
    };

    void ComputeDayWindow(SCStudyInterfaceRef sc, int openH, int openM,
                          bool isIntradayChart, bool isWeeklyOrLarger, const SCDateTime& refDT,
                          SCDateTime& outCurr, SCDateTime& outPrev)
    {
        SCDateTime earliest; earliest.SetDateTimeYMDHMS(1900, 1, 1, 0, 0, 0);
        outCurr = outPrev = earliest;
        if (sc.ArraySize <= 0) return;
        outCurr = GetDailySessionStart(refDT, openH, openM);

        if (!isWeeklyOrLarger)
        {
            for (int i = sc.ArraySize - 1; i >= 0; --i)
            {
                const SCDateTime dStart = GetDailySessionStart(sc.BaseDateTimeIn[i], openH, openM);
                if (dStart < outCurr) { outPrev = dStart; return; }
            }
            return;
        }

        // On >= 7-day Intraday charts, locate the actual prior trading session (skips weekends & holidays automatically)
        if (isIntradayChart)
        {
            const int lastIdx = sc.ArraySize - 1;
            const SCDateTime lastBarStart = sc.BaseDateTimeIn[lastIdx];
            if (lastBarStart < outCurr)
            {
                s_IntradayRecord rec;
                if (sc.ReadIntradayFileRecordForBarIndexAndSubIndex(lastIdx, 0, rec, IFLA_LOCK_READ_HOLD))
                {
                    const SCDateTime adjDT0 = rec.DateTime + sc.TimeScaleAdjustment;
                    const bool applyAdj = std::fabs(adjDT0.GetAsDouble() - lastBarStart.GetAsDouble())
                                        < std::fabs(rec.DateTime.GetAsDouble() - lastBarStart.GetAsDouble());
                    auto getRecDT = [&](const s_IntradayRecord& r) -> SCDateTime {
                        return applyAdj ? (r.DateTime + sc.TimeScaleAdjustment) : r.DateTime;
                    };

                    if (getRecDT(rec) < outCurr)
                    {
                        int lo = 0, hi = 1;
                        while (hi < 50000000)
                        {
                            if (!sc.ReadIntradayFileRecordForBarIndexAndSubIndex(lastIdx, hi, rec, IFLA_NO_CHANGE))
                                break;
                            if (getRecDT(rec) >= outCurr)
                                break;
                            lo = hi;
                            hi *= 2;
                        }
                        while (lo + 1 < hi)
                        {
                            const int mid = lo + (hi - lo) / 2;
                            if (!sc.ReadIntradayFileRecordForBarIndexAndSubIndex(lastIdx, mid, rec, IFLA_NO_CHANGE)
                                || getRecDT(rec) >= outCurr)
                                hi = mid;
                            else
                                lo = mid;
                        }
                        if (sc.ReadIntradayFileRecordForBarIndexAndSubIndex(lastIdx, lo, rec, IFLA_NO_CHANGE))
                        {
                            const SCDateTime prevTickDT = getRecDT(rec);
                            if (prevTickDT < outCurr)
                            {
                                outPrev = GetDailySessionStart(prevTickDT, openH, openM);
                                sc.ReadIntradayFileRecordForBarIndexAndSubIndex(-1, -1, rec, IFLA_RELEASE_AFTER_READ);
                                return;
                            }
                        }
                    }
                    sc.ReadIntradayFileRecordForBarIndexAndSubIndex(-1, -1, rec, IFLA_RELEASE_AFTER_READ);
                }
                else
                {
                    sc.ReadIntradayFileRecordForBarIndexAndSubIndex(-1, -1, rec, IFLA_RELEASE_AFTER_READ);
                }
            }

            // Prior trading day was in the previous weekly bar (e.g. brand-new week just opened after weekend/holiday)
            const int stopIdx = std::max(0, lastIdx - 3);
            for (int i = lastIdx - 1; i >= stopIdx; --i)
            {
                SCDateTime endDT = sc.GetEndingDateTimeForBarIndex(i);
                if (endDT < sc.BaseDateTimeIn[i]) endDT = sc.BaseDateTimeIn[i];
                const SCDateTime dStart = GetDailySessionStart(endDT, openH, openM);
                if (dStart < outCurr) { outPrev = dStart; return; }
            }
        }

        // Fallback for non-intraday charts: step back to prior Globex session open (Sun -> Thu skips weekend)
        int y = outCurr.GetYear(), m = outCurr.GetMonth(), d = outCurr.GetDay();
        const int dow = DayOfWeek(y, m, d);
        ShiftDays(y, m, d, (dow == 0) ? -3 : ((dow == 6) ? -2 : -1));
        outPrev.SetDateTimeYMDHMS(y, m, d, openH, openM, 0);
    }

    void AccumulateSettlementBar(SCStudyInterfaceRef sc, int barIdx, bool isLive, int openH, int openM,
                                 bool isIntradayChart, bool isAboveDaily,
                                 double tickSize, const std::vector<std::pair<int, TickVol>>& barVAP,
                                 AllInOneState* pState, ScidArchive& scidArc)
    {
        if (barIdx < 0 || barIdx >= sc.ArraySize || !pState || !isIntradayChart || isAboveDaily) return;

        SCDateTime barStart = sc.BaseDateTimeIn[barIdx];
        SCDateTime barEndDT = sc.GetEndingDateTimeForBarIndex(barIdx);
        if (barEndDT < barStart) barEndDT = barStart;
        const SCDateTime nextStart = (!isLive && barIdx + 1 < sc.ArraySize) ? sc.BaseDateTimeIn[barIdx + 1] : barEndDT;

        int y = barStart.GetYear(), m = barStart.GetMonth(), d = barStart.GetDay();
        const int settEndH = std::max(2, std::min(22, openH - 2));

        SCDateTime sessOpen; sessOpen.SetDateTimeYMDHMS(y, m, d, openH, openM, 0);
        if (barStart >= sessOpen) ShiftDays(y, m, d, 1); // 17:00 Globex bar settles on the next calendar date

        SCDateTime winStart, winEnd;
        bool matched = false, isEarlyClose = false;
        for (int tries = 0; tries < 3; ++tries)
        {
            winStart.SetDateTimeYMDHMS(y, m, d, settEndH - 1, 59, 30);
            winEnd.SetDateTimeYMDHMS(y, m, d, settEndH, 0, 0);
            if (barStart < winEnd && (isLive ? (barEndDT >= winEnd) : (nextStart > winStart)))
            {
                matched = true;
                break;
            }
            if (winStart >= nextStart) break;
            ShiftDays(y, m, d, 1);
        }

        // Scheduled early-close settlement (Christmas Eve / Black Friday / July 3: Globex closes ~12:15 CT, official CME settlement is 11:59:30-12:00:00 CT)
        // Full US stock-market holidays (MLK, Memorial, Labor, Thanksgiving) halt at 12:00 CT with NO CME settlement, so they are intentionally skipped.
        if (!matched && settEndH >= 4)
        {
            const SCDateTime dSess = GetDailySessionStart(barStart, openH, openM);
            int ey = dSess.GetYear(), em = dSess.GetMonth(), ed = dSess.GetDay();
            if (openH >= 12) ShiftDays(ey, em, ed, 1);
            const int earlyDateKey = ey * 10000 + em * 100 + ed;
            const bool alreadySettled = (!pState->Settlements.empty() && pState->Settlements.back().DateKey == earlyDateKey);

            if (!alreadySettled && barEndDT.GetYear() == ey && barEndDT.GetMonth() == em && barEndDT.GetDay() == ed)
            {
                const int earlyH     = settEndH - 3; // 12:00 CT (13:00 ET)
                const int endSecOfDay = barEndDT.GetHour() * 3600 + barEndDT.GetMinute() * 60 + barEndDT.GetSecond();
                const int c1215       = earlyH * 3600 + 15 * 60; // 12:15 CT Globex early close
                const bool near1215Close = (std::abs(endSecOfDay - c1215) <= 120);

                if (near1215Close)
                {
                    bool triggerEarly = false;
                    if (!isLive && barIdx + 1 < sc.ArraySize)
                    {
                        const SCDateTime nextDSess = GetDailySessionStart(sc.BaseDateTimeIn[barIdx + 1], openH, openM);
                        triggerEarly = (nextDSess > dSess);
                    }
                    else if (isLive && !sc.IsReplayRunning())
                    {
                        const bool marketIdle = (sc.CurrentSystemDateTime.GetAsDouble() >= barEndDT.GetAsDouble() + (2.0 / 1440.0));
                        triggerEarly = marketIdle;
                    }

                    if (triggerEarly)
                    {
                        y = ey; m = em; d = ed;
                        winStart.SetDateTimeYMDHMS(ey, em, ed, earlyH - 1, 59, 30);
                        winEnd.SetDateTimeYMDHMS(ey, em, ed, earlyH, 0, 0);
                        // On shorter timeframes (e.g. 15m/1H), the 12:00-12:15 bar starts at winEnd; step back to the bar containing 11:59:30
                        while (barIdx > 0 && sc.BaseDateTimeIn[barIdx] >= winEnd) { --barIdx; barStart = sc.BaseDateTimeIn[barIdx]; }
                        matched = true;
                        isEarlyClose = true;
                    }
                }
            }
        }
        if (!matched) return;

        const int dateKey = y * 10000 + m * 100 + d;
        if (isLive && pState->LiveSettBarIdx == barIdx && pState->LiveSettFinalizedDateKey == dateKey)
            return;

        // Accumulate into local totals so a live bar never mutates finalized multi-bar totals
        double sumV = 0.0, sumPV = 0.0, sHi = -1e18, sLo = 1e18;
        if (pState->SettDateKey == dateKey)
        {
            sumV = pState->SettSumV; sumPV = pState->SettSumPV;
            sHi  = pState->SettHi;   sLo   = pState->SettLo;
        }
        else if (!isLive)
        {
            pState->SettDateKey = dateKey;
            pState->SettSumV = pState->SettSumPV = 0.0;
            pState->SettHi = -1e18; pState->SettLo = 1e18;
        }

        if (!isEarlyClose && barStart >= winStart && nextStart <= winEnd)
        {
            sHi = std::max(sHi, (double)sc.High[barIdx]);
            sLo = std::min(sLo, (double)sc.Low[barIdx]);
            for (const auto& it : barVAP)
            {
                const double vol = (double)(it.second.AskVol + it.second.BidVol);
                if (vol > 0.0) { sumV += vol; sumPV += ((double)it.first * tickSize) * vol; }
            }
        }
        else
        {
            s_IntradayRecord rec;
            bool apiValid = false;
            if (sc.ReadIntradayFileRecordForBarIndexAndSubIndex(barIdx, 0, rec, IFLA_LOCK_READ_HOLD))
            {
                const double pxTol = std::max(4.0 * tickSize, 1e-4);
                const double px0   = (rec.Close > 0.0f) ? (double)rec.Close : (double)rec.Open;
                apiValid = isLive || (px0 <= 0.0)
                        || (px0 >= (double)sc.Low[barIdx] - pxTol && px0 <= (double)sc.High[barIdx] + pxTol);

                if (apiValid)
                {
                    const SCDateTime adjDT0 = rec.DateTime + sc.TimeScaleAdjustment;
                    const bool applyAdj = std::fabs(adjDT0.GetAsDouble() - barStart.GetAsDouble())
                                        < std::fabs(rec.DateTime.GetAsDouble() - barStart.GetAsDouble());
                    auto getRecDT = [&](const s_IntradayRecord& r) -> SCDateTime {
                        return applyAdj ? (r.DateTime + sc.TimeScaleAdjustment) : r.DateTime;
                    };

                    const SCDateTime dt0 = getRecDT(rec);
                    if (dt0 <= winEnd)
                    {
                        int startSub = 0;
                        if (dt0 < winStart)
                        {
                            // Exponential + binary search directly to window start (~30 probes instead of scanning entire day)
                            int lo = 0, hi = 1;
                            while (hi < 50000000)
                            {
                                if (!sc.ReadIntradayFileRecordForBarIndexAndSubIndex(barIdx, hi, rec, IFLA_NO_CHANGE))
                                    break;
                                if (getRecDT(rec) >= winStart)
                                    break;
                                lo = hi;
                                hi *= 2;
                            }
                            while (lo + 1 < hi)
                            {
                                const int mid = lo + (hi - lo) / 2;
                                if (!sc.ReadIntradayFileRecordForBarIndexAndSubIndex(barIdx, mid, rec, IFLA_NO_CHANGE)
                                    || getRecDT(rec) >= winStart)
                                    hi = mid;
                                else
                                    lo = mid;
                            }
                            startSub = std::max(0, hi - 4);
                        }

                        int subIdx = startSub;
                        while (sc.ReadIntradayFileRecordForBarIndexAndSubIndex(barIdx, subIdx, rec, IFLA_NO_CHANGE))
                        {
                            ++subIdx;
                            const SCDateTime recDT = getRecDT(rec);
                            if (recDT < winStart) continue;
                            if (recDT > winEnd)   break;
                            const double vol = (rec.TotalVolume > 0) ? (double)rec.TotalVolume : (double)(rec.AskVolume + rec.BidVolume);
                            if (vol <= 0.0) continue;
                            const bool single = (rec.Open <= 0.0f || rec.NumTrades <= 1);
                            const double rHi = single ? (double)rec.Close : (double)rec.High;
                            const double rLo = single ? (double)rec.Close : (double)rec.Low;
                            const double px  = single ? (double)rec.Close : (((double)rec.High + (double)rec.Low + (double)rec.Close) / 3.0);
                            if (px <= 0.0) continue;
                            sHi = std::max(sHi, rHi);
                            sLo = std::min(sLo, rLo);
                            sumV += vol; sumPV += px * vol;
                        }
                    }
                }
                sc.ReadIntradayFileRecordForBarIndexAndSubIndex(-1, -1, rec, IFLA_RELEASE_AFTER_READ);
            }
            else
            {
                sc.ReadIntradayFileRecordForBarIndexAndSubIndex(-1, -1, rec, IFLA_RELEASE_AFTER_READ);
            }

            if (!apiValid)
            {
                // Prior rolled contract (or unadjusted API record on [C][M] chart): read directly from .scid with exact offset
                ScidResolvedBar rb;
                if (scidArc.ResolveBar(sc, barIdx, tickSize, rb))
                {
                    const ScidFileInfo& sf = scidArc.Files[(size_t)rb.FileIdx];
                    const int64_t winStartUs = ChartDTToScidUs(sc, winStart);
                    const int64_t winEndUs   = ChartDTToScidUs(sc, winEnd);
                    if (winStartUs <= rb.BarUpperUs && winEndUs >= rb.BarStartUs)
                    {
                        int64_t sRec = ScidArchive::LowerBoundUs(sf, winStartUs, rb.StartRec, rb.EndRec);
                        if (sRec > rb.StartRec) --sRec;
                        LARGE_INTEGER pos;
                        pos.QuadPart = (LONGLONG)sf.HeaderSize + (LONGLONG)sRec * (LONGLONG)sizeof(ScidDiskRec);
                        if (::SetFilePointerEx(sf.Handle, pos, nullptr, FILE_BEGIN))
                        {
                            static constexpr int CHUNK_RECS = 1024;
                            ScidDiskRec buf[CHUNK_RECS];
                            int64_t rem = rb.EndRec - sRec;
                            bool done = false;
                            while (rem > 0 && !done)
                            {
                                const int want = (int)std::min<int64_t>((int64_t)CHUNK_RECS, rem);
                                DWORD br = 0;
                                if (!::ReadFile(sf.Handle, buf, (DWORD)(want * (int)sizeof(ScidDiskRec)), &br, nullptr)
                                    || br < (DWORD)sizeof(ScidDiskRec)) break;
                                const int got = (int)(br / (DWORD)sizeof(ScidDiskRec));
                                for (int i = 0; i < got; ++i)
                                {
                                    const ScidDiskRec& r = buf[i];
                                    if (r.DateTimeUs < winStartUs) continue;
                                    if (r.DateTimeUs > winEndUs) { done = true; break; }
                                    const double vol = (r.TotalVolume > 0) ? (double)r.TotalVolume : (double)(r.AskVolume + r.BidVolume);
                                    if (vol <= 0.0) continue;
                                    const bool single = (r.Open <= 0.0f || r.NumTrades <= 1);
                                    const double rHi = (single ? (double)r.Close : (double)r.High) + rb.PriceOffset;
                                    const double rLo = (single ? (double)r.Close : (double)r.Low)  + rb.PriceOffset;
                                    const double px  = (single ? (double)r.Close : (((double)r.High + (double)r.Low + (double)r.Close) / 3.0)) + rb.PriceOffset;
                                    if (px <= 0.0) continue;
                                    sHi = std::max(sHi, rHi);
                                    sLo = std::min(sLo, rLo);
                                    sumV += vol; sumPV += px * vol;
                                }
                                rem -= got;
                                if (got < want) break;
                            }
                        }
                    }
                }
            }
        }

        if (!isLive)
        {
            pState->SettSumV = sumV; pState->SettSumPV = sumPV;
            pState->SettHi   = sHi;  pState->SettLo    = sLo;
        }
        else
        {
            pState->LiveSettBarIdx = barIdx;
            pState->LiveSettFinalizedDateKey = dateKey;
        }

        if (sumV > 0.0 && sHi >= sLo)
        {
            const double rawVw = sumPV / sumV;
            SettlementRecord srec;
            srec.DateKey      = dateKey;
            srec.StartBar     = barIdx; // Anchor directly on the bar where 14:59:30 CT (or early close) occurred
            srec.NextSessionOpen.SetDateTimeYMDHMS(y, m, d, openH, openM, 0);
            srec.SettPrice    = (tickSize > 0.0) ? (std::round(rawVw / tickSize) * tickSize) : rawVw;
            srec.High         = sHi;
            srec.Low          = sLo;
            srec.HasRange     = true;
            srec.IsEarlyClose = isEarlyClose;
            if (pState->Settlements.empty() || pState->Settlements.back().DateKey != dateKey)
                pState->Settlements.push_back(srec);
            else
            {
                srec.StartBar = std::min(pState->Settlements.back().StartBar, barIdx);
                pState->Settlements.back() = srec;
            }
        }
    }

    // Single incremental pass over 1-tick records: exact Delta Min/Max + exact Sub-Bar Tick VWAP (all 5 TFs)
    void ComputeBarTickStats(SCStudyInterfaceRef sc, int idx, bool isLive,
                             bool wantDelta, bool wantSubVwap, const bool vwapEnabled[V_COUNT],
                             int numSlices, double tickSize, AllInOneState* pState, ScidArchive& scidArc)
    {
        if (idx < 0 || idx >= sc.ArraySize || !pState || (!wantDelta && !wantSubVwap)) return;
        pState->EnsureArrays(sc.ArraySize);

        const int slices = std::max(8, std::min(MAX_SUB_SLICES, numSlices));
        const BarTickMeta& meta = pState->BarMeta[(size_t)idx];
        const double barStartD  = sc.BaseDateTimeIn[idx].GetAsDouble();
        double barDurD = (sc.SecondsPerBar > 0) ? ((double)sc.SecondsPerBar / 86400.0) : 0.0;
        if (barDurD <= 0.0)
        {
            if (idx + 1 < sc.ArraySize) barDurD = sc.BaseDateTimeIn[idx + 1].GetAsDouble() - barStartD;
            else if (idx > 0)           barDurD = barStartD - sc.BaseDateTimeIn[idx - 1].GetAsDouble();
        }

        int startSub = 0; bool decidedAdj = false, applyAdj = false, hasRec = false;
        int64_t cum = 0, minD = 0, maxD = 0;
        VwapAccum acc[V_COUNT];
        SlotSample locSlots[V_COUNT][MAX_SUB_SLICES];
        SlotSample (*slots)[MAX_SUB_SLICES] = locSlots;

        for (int v = 0; v < V_COUNT; ++v) acc[v] = meta.StartAcc[v];

        const bool cacheCoversReq = (!wantDelta || pState->LiveTickWantDelta)
                                 && (!wantSubVwap || pState->LiveTickWantSubVwap);
        if (isLive)
        {
            if (pState->LiveTickBarIdx != idx || !cacheCoversReq)
            {
                pState->ResetLiveTickOnly();
                pState->LiveTickBarIdx = idx;
                pState->LiveTickWantDelta = wantDelta;
                pState->LiveTickWantSubVwap = wantSubVwap;
                for (int v = 0; v < V_COUNT; ++v) pState->LiveVwapAcc[v] = meta.StartAcc[v];
            }
            startSub = pState->LiveCommittedSubCnt; decidedAdj = pState->LiveDecidedAdj;
            applyAdj = pState->LiveApplyAdj; cum = pState->LiveCommittedCum;
            minD = pState->LiveCommittedMin; maxD = pState->LiveCommittedMax;
            hasRec = pState->LiveCommittedHas;
            for (int v = 0; v < V_COUNT; ++v) acc[v] = pState->LiveVwapAcc[v];
            slots = pState->LiveSlots;
        }
        else if (pState->LiveTickBarIdx == idx && cacheCoversReq)
        {
            startSub = pState->LiveCommittedSubCnt; decidedAdj = pState->LiveDecidedAdj;
            applyAdj = pState->LiveApplyAdj; cum = pState->LiveCommittedCum;
            minD = pState->LiveCommittedMin; maxD = pState->LiveCommittedMax;
            hasRec = pState->LiveCommittedHas;
            for (int v = 0; v < V_COUNT; ++v) acc[v] = pState->LiveVwapAcc[v];
            slots = pState->LiveSlots;
        }

        s_IntradayRecord rec;
        int subIdx = startSub, prevSub = startSub, lastSlotIdx = -1;
        bool firstCall = true, gotAnyNew = false, prevHas = hasRec;
        int64_t prevCum = cum, prevMin = minD, prevMax = maxD;
        VwapAccum prevAcc[V_COUNT];
        SlotSample savedSlot[V_COUNT];

        while (sc.ReadIntradayFileRecordForBarIndexAndSubIndex(idx, subIdx, rec, firstCall ? IFLA_LOCK_READ_HOLD : IFLA_NO_CHANGE))
        {
            if (firstCall && !isLive)
            {
                const double pxTol = std::max(4.0 * tickSize, 1e-4);
                const double px0 = (rec.Close > 0.0f) ? (double)rec.Close : (double)rec.Open;
                if (px0 > 0.0 && (px0 < (double)sc.Low[idx] - pxTol || px0 > (double)sc.High[idx] + pxTol))
                    break; // Unadjusted API record on back-adjusted chart -> fall through to ScidArchive
            }
            firstCall = false;
            prevSub = subIdx; prevCum = cum; prevMin = minD; prevMax = maxD; prevHas = hasRec;
            for (int v = 0; v < V_COUNT; ++v) prevAcc[v] = acc[v];
            lastSlotIdx = -1;

            if (wantDelta)
            {
                cum += (int64_t)rec.AskVolume - (int64_t)rec.BidVolume;
                if (!hasRec) { minD = maxD = cum; hasRec = true; }
                else { minD = std::min(minD, cum); maxD = std::max(maxD, cum); }
            }

            if (wantSubVwap && meta.Valid)
            {
                const double vol = (rec.TotalVolume > 0) ? (double)rec.TotalVolume : (double)(rec.AskVolume + rec.BidVolume);
                const bool single = (rec.Open <= 0.0f || rec.NumTrades <= 1);
                const double px = single ? (double)rec.Close : (((double)rec.High + (double)rec.Low + (double)rec.Close) / 3.0);
                if (vol > 0.0 && px > 0.0)
                {
                    if (!decidedAdj)
                    {
                        const SCDateTime adjDT = rec.DateTime + sc.TimeScaleAdjustment;
                        applyAdj = std::fabs(adjDT.GetAsDouble() - barStartD) < std::fabs(rec.DateTime.GetAsDouble() - barStartD);
                        decidedAdj = true;
                    }
                    const double recT = (applyAdj ? (rec.DateTime + sc.TimeScaleAdjustment) : rec.DateTime).GetAsDouble();
                    double frac = (barDurD > 1e-9) ? ((recT - barStartD) / barDurD) : 1.0;
                    frac = std::max(0.0, std::min(1.0, frac));
                    const int slot = std::max(0, std::min(slices - 1, (int)(frac * (double)slices)));
                    lastSlotIdx = slot;

                    double vw = 0.0, sd = 0.0;
                    for (int v = 0; v < V_COUNT; ++v)
                    {
                        savedSlot[v] = slots[v][slot];
                        if (vwapEnabled[v] && meta.InVwap[v])
                        {
                            acc[v].AddSample(px, vol);
                            if (acc[v].Compute(vw, sd))
                            {
                                slots[v][slot].Set = true;
                                slots[v][slot].Pt  = { (float)frac, (float)vw, (float)sd };
                            }
                        }
                    }
                }
            }
            ++subIdx; gotAnyNew = true;
        }
        sc.ReadIntradayFileRecordForBarIndexAndSubIndex(-1, -1, rec, IFLA_RELEASE_AFTER_READ);

        // Prior rolled contract on continuous chart: read exact 1-tick H/L delta & back-adjusted sub-bar VWAP from its .scid
        if (!isLive && !gotAnyNew)
        {
            ScidResolvedBar rb;
            if (scidArc.ResolveBar(sc, idx, tickSize, rb))
            {
                const ScidFileInfo& sf = scidArc.Files[(size_t)rb.FileIdx];
                const double barDurUs = std::max(1.0, (double)(rb.BarUpperUs - rb.BarStartUs));
                LARGE_INTEGER pos;
                pos.QuadPart = (LONGLONG)sf.HeaderSize + (LONGLONG)rb.StartRec * (LONGLONG)sizeof(ScidDiskRec);
                if (::SetFilePointerEx(sf.Handle, pos, nullptr, FILE_BEGIN))
                {
                    static constexpr int CHUNK_RECS = 1024;
                    ScidDiskRec buf[CHUNK_RECS];
                    int64_t rem = rb.EndRec - rb.StartRec;
                    while (rem > 0)
                    {
                        const int want = (int)std::min<int64_t>((int64_t)CHUNK_RECS, rem);
                        DWORD br = 0;
                        if (!::ReadFile(sf.Handle, buf, (DWORD)(want * (int)sizeof(ScidDiskRec)), &br, nullptr)
                            || br < (DWORD)sizeof(ScidDiskRec)) break;
                        const int got = (int)(br / (DWORD)sizeof(ScidDiskRec));
                        for (int i = 0; i < got; ++i)
                        {
                            const ScidDiskRec& r = buf[i];
                            if (wantDelta)
                            {
                                cum += (int64_t)r.AskVolume - (int64_t)r.BidVolume;
                                if (!hasRec) { minD = maxD = cum; hasRec = true; }
                                else { minD = std::min(minD, cum); maxD = std::max(maxD, cum); }
                            }
                            if (wantSubVwap && meta.Valid)
                            {
                                const double vol = (r.TotalVolume > 0) ? (double)r.TotalVolume : (double)(r.AskVolume + r.BidVolume);
                                const bool single = (r.Open <= 0.0f || r.NumTrades <= 1);
                                const double px = (single ? (double)r.Close : (((double)r.High + (double)r.Low + (double)r.Close) / 3.0)) + rb.PriceOffset;
                                if (vol > 0.0 && px > 0.0)
                                {
                                    double frac = (double)(r.DateTimeUs - rb.BarStartUs) / barDurUs;
                                    frac = std::max(0.0, std::min(1.0, frac));
                                    const int slot = std::max(0, std::min(slices - 1, (int)(frac * (double)slices)));
                                    double vw = 0.0, sd = 0.0;
                                    for (int v = 0; v < V_COUNT; ++v)
                                    {
                                        if (vwapEnabled[v] && meta.InVwap[v])
                                        {
                                            acc[v].AddSample(px, vol);
                                            if (acc[v].Compute(vw, sd))
                                            {
                                                slots[v][slot].Set = true;
                                                slots[v][slot].Pt  = { (float)frac, (float)vw, (float)sd };
                                            }
                                        }
                                    }
                                }
                            }
                        }
                        rem -= got;
                        if (got < want) break;
                    }
                }
            }
        }

        if (wantDelta)
        {
            BarDeltaStats& out = pState->BarDeltas[(size_t)idx];
            if (hasRec) out = { cum, minD, maxD, true };
            else
            {
                const int64_t net = (int64_t)sc.AskVolume[idx] - (int64_t)sc.BidVolume[idx];
                out = { net, std::min<int64_t>(0, net), std::max<int64_t>(0, net), true };
            }
        }

        if (wantSubVwap && meta.Valid)
        {
            for (int v = 0; v < V_COUNT; ++v)
            {
                BarSubVwap& dst = pState->VwapSub[v][(size_t)idx];
                dst.Pts.clear(); dst.Built = false; dst.PeriodId = 0;
                if (!vwapEnabled[v] || !meta.InVwap[v]) continue;
                bool anySet = false;
                for (int s = 0; s < slices; ++s) if (slots[v][s].Set) { anySet = true; break; }
                if (!anySet) continue;

                dst.Built = true;
                dst.PeriodId = meta.PeriodId[v];
                double vw = 0.0, sd = 0.0;
                if (meta.StartAcc[v].Compute(vw, sd)) dst.Pts.push_back({ 0.0f, (float)vw, (float)sd });
                for (int s = 0; s < slices; ++s)
                {
                    if (!slots[v][s].Set) continue;
                    if (!dst.Pts.empty() && std::fabs(dst.Pts.back().Frac - slots[v][s].Pt.Frac) < 1e-4f)
                        dst.Pts.back() = slots[v][s].Pt;
                    else
                        dst.Pts.push_back(slots[v][s].Pt);
                }
                if (!isLive && acc[v].Compute(vw, sd))
                {
                    if (dst.Pts.empty() || dst.Pts.back().Frac < 0.999f) dst.Pts.push_back({ 1.0f, (float)vw, (float)sd });
                    else dst.Pts.back() = { 1.0f, (float)vw, (float)sd };
                }
            }
        }

        if (isLive)
        {
            if (gotAnyNew)
            {
                if (lastSlotIdx >= 0) for (int v = 0; v < V_COUNT; ++v) slots[v][lastSlotIdx] = savedSlot[v];
                pState->LiveCommittedSubCnt = prevSub; pState->LiveDecidedAdj = decidedAdj; pState->LiveApplyAdj = applyAdj;
                pState->LiveCommittedCum = prevCum; pState->LiveCommittedMin = prevMin; pState->LiveCommittedMax = prevMax;
                pState->LiveCommittedHas = prevHas;
                for (int v = 0; v < V_COUNT; ++v) pState->LiveVwapAcc[v] = prevAcc[v];
            }
        }
        else
        {
            pState->BarTickBuilt[(size_t)idx] = 1;
            if (pState->LiveTickBarIdx == idx) pState->ResetLiveTickOnly();
        }
    }

    void ExtractBarVAP(SCStudyInterfaceRef sc, int barIdx, std::vector<std::pair<int, TickVol>>& outVec)
    {
        outVec.clear();
        const double tickSize = (sc.TickSize > 0.0) ? sc.TickSize : 0.25;
        if (sc.VolumeAtPriceForBars != nullptr)
        {
            const int cnt = sc.VolumeAtPriceForBars->GetSizeAtBarIndex((unsigned int)barIdx);
            if (cnt > 0)
            {
                outVec.reserve((size_t)cnt);
                for (int v = 0; v < cnt; ++v)
                {
                    const s_VolumeAtPriceV2* p = nullptr;
                    if (!sc.VolumeAtPriceForBars->GetVAPElementAtIndex((unsigned int)barIdx, v, &p) || !p) continue;
                    uint64_t a = (uint64_t)p->AskVolume, b = (uint64_t)p->BidVolume, t = (uint64_t)p->Volume;
                    if (a == 0 && b == 0 && t > 0) { a = t / 2; b = t - a; }
                    else if (t == 0) t = a + b;
                    if (t > 0) outVec.push_back(std::make_pair(p->PriceInTicks, TickVol{ a, b }));
                }
                if (!outVec.empty()) return;
            }
        }
        const uint64_t barVol = (uint64_t)std::max(0.0, (double)sc.Volume[barIdx]);
        if (barVol > 0)
        {
            const double hlc3 = ((double)sc.High[barIdx] + (double)sc.Low[barIdx] + (double)sc.Close[barIdx]) / 3.0;
            uint64_t a = (uint64_t)sc.AskVolume[barIdx], b = (uint64_t)sc.BidVolume[barIdx];
            if (a == 0 && b == 0) { a = barVol / 2; b = barVol - a; }
            outVec.push_back(std::make_pair((int)std::llround(hlc3 / tickSize), TickVol{ a, b }));
        }
    }

    void AddBarToVwap(const std::vector<std::pair<int, TickVol>>& v, double tickSize, VwapAccum& acc)
    {
        for (const auto& it : v)
        {
            const uint64_t tot = it.second.AskVol + it.second.BidVol;
            if (tot > 0) acc.AddSample((double)it.first * tickSize, (double)tot);
        }
    }

    // Tick-exact boundary splitter: runs ONLY on multi-day .scid bars that straddle a period reset (or the live week)
    bool ProcessBoundarySplitBar(SCStudyInterfaceRef sc, int idx, bool isLive,
                                 int openH, int openM, int contractMode, int hideRollMonthMode,
                                 int keepHistVwaps, bool isWeeklyOrLarger, double tickSize, double vaPct,
                                 uint32_t devMask, const SCDateTime winStart[P_COUNT],
                                 AllInOneState* pState, ScidArchive& scidArc)
    {
        const double barStartD = sc.BaseDateTimeIn[idx].GetAsDouble();

        int startSub = 0; bool decidedAdj = false, applyAdj = false, hasDelta = false;
        int64_t cumD = 0, minD = 0, maxD = 0;
        VwapAccum  vAcc[V_COUNT];
        SCDateTime vStart[V_COUNT];
        int        vPid[V_COUNT];
        bool       lastVwapValid[V_COUNT];

        if (isLive)
        {
            if (pState->LiveSplitBarIdx != idx)
            {
                pState->ResetLiveSplitCache();
                pState->LiveSplitBarIdx = idx;
                for (int v = 0; v < V_COUNT; ++v)
                {
                    pState->LiveSplitVwapAcc[v]   = pState->VwapAcc[v];
                    pState->LiveSplitVwapStart[v] = pState->CurVwapPeriodStart[v];
                    pState->LiveSplitVwapPid[v]   = pState->CurVwapPeriodId[v];
                    pState->LiveSplitVwapValid[v] = false;
                }
            }
            startSub   = pState->LiveSplitSubCnt;
            decidedAdj = pState->LiveSplitDecidedAdj;
            applyAdj   = pState->LiveSplitApplyAdj;
            hasDelta   = pState->LiveSplitHasDelta;
            cumD       = pState->LiveSplitCum;
            minD       = pState->LiveSplitMin;
            maxD       = pState->LiveSplitMax;
            for (int v = 0; v < V_COUNT; ++v)
            {
                vAcc[v]          = pState->LiveSplitVwapAcc[v];
                vStart[v]        = pState->LiveSplitVwapStart[v];
                vPid[v]          = pState->LiveSplitVwapPid[v];
                lastVwapValid[v] = pState->LiveSplitVwapValid[v];
            }
        }
        else
        {
            for (int v = 0; v < V_COUNT; ++v)
            {
                vAcc[v]          = pState->VwapAcc[v];
                vStart[v]        = pState->CurVwapPeriodStart[v];
                vPid[v]          = pState->CurVwapPeriodId[v];
                lastVwapValid[v] = false;
            }
        }

        s_IntradayRecord rec;
        int subIdx = startSub;
        bool firstCall = true, hasPending = false, gotAnyTick = false, pendHasDelta = hasDelta;
        int pendSub = startSub, pendTick = 0;
        int64_t pendCumD = cumD, pendMinD = minD, pendMaxD = maxD;
        uint64_t pendA = 0, pendB = 0;
        unsigned int pendMask = 0, touchedProfMask = 0;
        VwapAccum  pendVAcc[V_COUNT];
        SCDateTime pendVStart[V_COUNT];
        int        pendVPid[V_COUNT];
        bool       pendVValid[V_COUNT] = { false, false, false, false, false };

        int64_t cachedMinKey = -1;
        SCDateTime tVwapStart[V_COUNT];
        bool tMonthSkewed = false;

        while (sc.ReadIntradayFileRecordForBarIndexAndSubIndex(idx, subIdx, rec, firstCall ? IFLA_LOCK_READ_HOLD : IFLA_NO_CHANGE))
        {
            if (firstCall && !isLive)
            {
                const double pxTol = std::max(4.0 * tickSize, 1e-4);
                const double px0 = (rec.Close > 0.0f) ? (double)rec.Close : (double)rec.Open;
                if (px0 > 0.0 && (px0 < (double)sc.Low[idx] - pxTol || px0 > (double)sc.High[idx] + pxTol))
                    break; // Unadjusted API record on back-adjusted chart -> fall through to ScidArchive
            }
            firstCall = false;

            // Commit the previous live record permanently before advancing
            if (isLive && hasPending)
            {
                for (int p = 0; p < P_COUNT; ++p)
                {
                    if (pendMask & (1u << p))
                    {
                        TickVol& tv = pState->LiveSplitCommitted[p][pendTick];
                        tv.AskVol += pendA; tv.BidVol += pendB;
                    }
                }
                pState->LiveSplitSubCnt     = pendSub + 1;
                pState->LiveSplitDecidedAdj = decidedAdj;
                pState->LiveSplitApplyAdj   = applyAdj;
                pState->LiveSplitHasDelta   = pendHasDelta;
                pState->LiveSplitCum        = pendCumD;
                pState->LiveSplitMin        = pendMinD;
                pState->LiveSplitMax        = pendMaxD;
                for (int v = 0; v < V_COUNT; ++v)
                {
                    pState->LiveSplitVwapAcc[v]   = pendVAcc[v];
                    pState->LiveSplitVwapStart[v] = pendVStart[v];
                    pState->LiveSplitVwapPid[v]   = pendVPid[v];
                    pState->LiveSplitVwapValid[v] = pendVValid[v];
                }
            }

            if (!decidedAdj)
            {
                const SCDateTime adjDT = rec.DateTime + sc.TimeScaleAdjustment;
                applyAdj = std::fabs(adjDT.GetAsDouble() - barStartD) < std::fabs(rec.DateTime.GetAsDouble() - barStartD);
                decidedAdj = true;
            }
            const SCDateTime recDT = applyAdj ? (rec.DateTime + sc.TimeScaleAdjustment) : rec.DateTime;

            cumD += (int64_t)rec.AskVolume - (int64_t)rec.BidVolume;
            if (!hasDelta) { minD = maxD = cumD; hasDelta = true; }
            else { minD = std::min(minD, cumD); maxD = std::max(maxD, cumD); }

            uint64_t a = (uint64_t)rec.AskVolume, b = (uint64_t)rec.BidVolume;
            const uint64_t tot = (a + b > 0) ? (a + b) : (uint64_t)rec.TotalVolume;
            const bool single = (rec.Open <= 0.0f || rec.NumTrades <= 1);
            const double px   = single ? (double)rec.Close : (((double)rec.High + (double)rec.Low + (double)rec.Close) / 3.0);

            unsigned int mask = 0;
            int tick = 0;
            if (tot > 0 && px > 0.0)
            {
                if (a == 0 && b == 0) { a = tot / 2; b = tot - a; }
                tick = (int)std::llround(px / tickSize);

                const int64_t minKey = (int64_t)std::floor(recDT.GetAsDouble() * 1440.0 + 1e-6);
                if (minKey != cachedMinKey)
                {
                    cachedMinKey = minKey;
                    SCDateTime tmpPrev;
                    ComputeYearWindow(recDT, openH, openM, tVwapStart[V_YEAR], tmpPrev);
                    ComputeContractWindow(recDT, contractMode, openH, openM, tVwapStart[V_CTR], tmpPrev);
                    ComputeMonthWindow(recDT, openH, openM, tVwapStart[V_MONTH], tmpPrev);
                    ComputeWeekWindow(recDT, openH, openM, tVwapStart[V_WEEK], tmpPrev);
                    tVwapStart[V_DAY] = GetDailySessionStart(recDT, openH, openM);
                    tMonthSkewed = IsMonthSkewedByRollover(recDT, contractMode, openH, openM, hideRollMonthMode);
                }

                const bool inP[P_COUNT] = {
                    (recDT >= winStart[P_PREV_YEAR]  && recDT < winStart[P_YEAR]),
                    (recDT >= winStart[P_YEAR]),
                    (contractMode != 3 && winStart[P_PREV_CTR] < winStart[P_CTR] && recDT >= winStart[P_PREV_CTR] && recDT < winStart[P_CTR]),
                    (recDT >= winStart[P_CTR]),
                    (!tMonthSkewed && recDT >= winStart[P_PREV_MONTH] && recDT < winStart[P_MONTH]),
                    (!tMonthSkewed && recDT >= winStart[P_MONTH]),
                    (recDT >= winStart[P_PREV_WEEK]  && recDT < winStart[P_WEEK]),
                    (recDT >= winStart[P_WEEK]),
                    (winStart[P_PREV_DAY] < winStart[P_DAY] && recDT >= winStart[P_PREV_DAY] && recDT < winStart[P_DAY]),
                    (recDT >= winStart[P_DAY])
                };
                for (int p = 0; p < P_COUNT; ++p)
                {
                    if (!inP[p]) continue;
                    mask |= (1u << p);
                    if (!isLive) pState->Prof[p].AddTick(tick, a, b);
                }
                touchedProfMask |= mask;

                for (int v = 0; v < V_COUNT; ++v)
                {
                    if (vPid[v] == 0 || tVwapStart[v] != vStart[v])
                    {
                        vAcc[v].Reset();
                        vStart[v] = tVwapStart[v];
                        ++vPid[v];
                    }
                    const bool allowed = ((keepHistVwaps != 0) ? true : inP[v * 2 + 1]) && !(v == V_MONTH && tMonthSkewed);
                    lastVwapValid[v] = allowed && (!isWeeklyOrLarger || v != V_DAY || isLive);
                    if (allowed) vAcc[v].AddSample(px, (double)tot);
                }
            }

            if (isLive)
            {
                hasPending = true;
                pendSub = subIdx; pendTick = tick; pendA = a; pendB = b; pendMask = mask;
                pendHasDelta = hasDelta; pendCumD = cumD; pendMinD = minD; pendMaxD = maxD;
                for (int v = 0; v < V_COUNT; ++v)
                {
                    pendVAcc[v] = vAcc[v]; pendVStart[v] = vStart[v];
                    pendVPid[v] = vPid[v]; pendVValid[v] = lastVwapValid[v];
                }
            }
            gotAnyTick = true;
            ++subIdx;
        }
        sc.ReadIntradayFileRecordForBarIndexAndSubIndex(-1, -1, rec, IFLA_RELEASE_AFTER_READ);

        // Prior rolled contract on continuous chart: split boundary week directly from its .scid with exact [C][M] offset
        if (!isLive && !gotAnyTick)
        {
            ScidResolvedBar rb;
            if (scidArc.ResolveBar(sc, idx, tickSize, rb))
            {
                const ScidFileInfo& sf = scidArc.Files[(size_t)rb.FileIdx];
                const SCDateTime barStartDT = sc.BaseDateTimeIn[idx];
                const SCDateTime barEndDT   = sc.GetEndingDateTimeForBarIndex(idx);
                const double offStartDays   = barStartDT.GetAsDouble() - (double)rb.BarStartUs / 86400000000.0;
                const double offEndDays     = (barEndDT > barStartDT)
                    ? (barEndDT.GetAsDouble() - (double)ChartDTToScidUs(sc, barEndDT) / 86400000000.0)
                    : offStartDays;
                const bool constantTzOff = (std::fabs(offStartDays - offEndDays) < 1e-6);

                LARGE_INTEGER pos;
                pos.QuadPart = (LONGLONG)sf.HeaderSize + (LONGLONG)rb.StartRec * (LONGLONG)sizeof(ScidDiskRec);
                if (::SetFilePointerEx(sf.Handle, pos, nullptr, FILE_BEGIN))
                {
                    static constexpr int CHUNK_RECS = 1024;
                    ScidDiskRec buf[CHUNK_RECS];
                    int64_t rem = rb.EndRec - rb.StartRec;
                    double curTzOffDays = offStartDays;
                    int64_t lastUtcMinKey = -1;
                    while (rem > 0)
                    {
                        const int want = (int)std::min<int64_t>((int64_t)CHUNK_RECS, rem);
                        DWORD br = 0;
                        if (!::ReadFile(sf.Handle, buf, (DWORD)(want * (int)sizeof(ScidDiskRec)), &br, nullptr)
                            || br < (DWORD)sizeof(ScidDiskRec)) break;
                        const int got = (int)(br / (DWORD)sizeof(ScidDiskRec));
                        for (int i = 0; i < got; ++i)
                        {
                            const ScidDiskRec& r = buf[i];
                            cumD += (int64_t)r.AskVolume - (int64_t)r.BidVolume;
                            if (!hasDelta) { minD = maxD = cumD; hasDelta = true; }
                            else { minD = std::min(minD, cumD); maxD = std::max(maxD, cumD); }
                            uint64_t a = (uint64_t)r.AskVolume, b = (uint64_t)r.BidVolume;
                            const uint64_t tot = (a + b > 0) ? (a + b) : (uint64_t)r.TotalVolume;
                            const bool single = (r.Open <= 0.0f || r.NumTrades <= 1);
                            const double px = (single ? (double)r.Close : (((double)r.High + (double)r.Low + (double)r.Close) / 3.0)) + rb.PriceOffset;
                            if (tot == 0 || px <= 0.0) continue;
                            if (a == 0 && b == 0) { a = tot / 2; b = tot - a; }
                            const int tick = (int)std::llround(px / tickSize);

                            const double utcDays = (double)r.DateTimeUs / 86400000000.0;
                            if (!constantTzOff)
                            {
                                const int64_t uMin = r.DateTimeUs / 60000000LL;
                                if (uMin != lastUtcMinKey)
                                {
                                    lastUtcMinKey = uMin;
                                    const SCDateTime cdt = sc.ConvertDateTimeToChartTimeZone(SCDateTime(utcDays), TIMEZONE_UTC);
                                    curTzOffDays = cdt.GetAsDouble() - utcDays;
                                }
                            }
                            const SCDateTime recDT(utcDays + curTzOffDays);

                            const int64_t minKey = (int64_t)std::floor(recDT.GetAsDouble() * 1440.0 + 1e-6);
                            if (minKey != cachedMinKey)
                            {
                                cachedMinKey = minKey;
                                SCDateTime tmpPrev;
                                ComputeYearWindow(recDT, openH, openM, tVwapStart[V_YEAR], tmpPrev);
                                ComputeContractWindow(recDT, contractMode, openH, openM, tVwapStart[V_CTR], tmpPrev);
                                ComputeMonthWindow(recDT, openH, openM, tVwapStart[V_MONTH], tmpPrev);
                                ComputeWeekWindow(recDT, openH, openM, tVwapStart[V_WEEK], tmpPrev);
                                tVwapStart[V_DAY] = GetDailySessionStart(recDT, openH, openM);
                                tMonthSkewed = IsMonthSkewedByRollover(recDT, contractMode, openH, openM, hideRollMonthMode);
                            }

                            const bool inP[P_COUNT] = {
                                (recDT >= winStart[P_PREV_YEAR]  && recDT < winStart[P_YEAR]),
                                (recDT >= winStart[P_YEAR]),
                                (contractMode != 3 && winStart[P_PREV_CTR] < winStart[P_CTR] && recDT >= winStart[P_PREV_CTR] && recDT < winStart[P_CTR]),
                                (recDT >= winStart[P_CTR]),
                                (!tMonthSkewed && recDT >= winStart[P_PREV_MONTH] && recDT < winStart[P_MONTH]),
                                (!tMonthSkewed && recDT >= winStart[P_MONTH]),
                                (recDT >= winStart[P_PREV_WEEK]  && recDT < winStart[P_WEEK]),
                                (recDT >= winStart[P_WEEK]),
                                (winStart[P_PREV_DAY] < winStart[P_DAY] && recDT >= winStart[P_PREV_DAY] && recDT < winStart[P_DAY]),
                                (recDT >= winStart[P_DAY])
                            };
                            unsigned int mask = 0;
                            for (int p = 0; p < P_COUNT; ++p)
                            {
                                if (!inP[p]) continue;
                                mask |= (1u << p);
                                pState->Prof[p].AddTick(tick, a, b);
                            }
                            touchedProfMask |= mask;

                            for (int v = 0; v < V_COUNT; ++v)
                            {
                                if (vPid[v] == 0 || tVwapStart[v] != vStart[v])
                                {
                                    vAcc[v].Reset();
                                    vStart[v] = tVwapStart[v];
                                    ++vPid[v];
                                }
                                const bool allowed = ((keepHistVwaps != 0) ? true : inP[v * 2 + 1]) && !(v == V_MONTH && tMonthSkewed);
                                lastVwapValid[v] = allowed && (!isWeeklyOrLarger || v != V_DAY);
                                if (allowed) vAcc[v].AddSample(px, (double)tot);
                            }
                            gotAnyTick = true;
                        }
                        rem -= got;
                        if (got < want) break;
                    }
                }
            }
            if (!gotAnyTick) return false; // Missing .scid on disk: fall back cleanly to bar-level VAP
        }

        if (isLive)
        {
            for (int p = 0; p < P_COUNT; ++p)
            {
                auto& dst = pState->LiveSplitApplied[p];
                dst.clear();
                dst.reserve(pState->LiveSplitCommitted[p].size() + 1);
                for (const auto& kv : pState->LiveSplitCommitted[p]) dst.push_back(kv);
                if (hasPending && (pendMask & (1u << p)) && (pendA + pendB > 0))
                    dst.push_back(std::make_pair(pendTick, TickVol{ pendA, pendB }));
                if (!dst.empty())
                {
                    pState->Prof[p].AddBar(dst);
                    touchedProfMask |= (1u << p);
                }
            }
        }
        else
        {
            for (int v = 0; v < V_COUNT; ++v)
            {
                pState->VwapAcc[v]            = vAcc[v];
                pState->CurVwapPeriodStart[v] = vStart[v];
                pState->CurVwapPeriodId[v]    = vPid[v];
            }
        }

        for (int p = 0; p < P_COUNT; ++p)
        {
            pState->DevSeries[p][(size_t)idx].Valid = false;
            if ((devMask & (1u << p)) && (touchedProfMask & (1u << p)))
            {
                double poc = 0.0, vah = 0.0, val = 0.0;
                if (pState->Prof[p].ComputeLevels(tickSize, vaPct, poc, vah, val))
                    pState->DevSeries[p][(size_t)idx] = { (float)poc, (float)vah, (float)val, true };
            }
        }

        if (hasDelta)
            pState->BarDeltas[(size_t)idx] = { cumD, minD, maxD, true };

        for (int v = 0; v < V_COUNT; ++v)
        {
            double vw = 0.0, sd = 0.0;
            if (lastVwapValid[v] && vAcc[v].Compute(vw, sd))
            {
                pState->VwapSeries[v][(size_t)idx] = { (float)vw, (float)sd, true, vPid[v] };
            }
            else
            {
                pState->VwapSeries[v][(size_t)idx].Valid = false;
            }
        }
        return true;
    }

    void UpdateHtfCandleList(std::vector<HtfCandle>& list, const SCDateTime& periodStart,
                             int idx, bool isLive, double o, double h, double l, double c)
    {
        if (list.empty() || list.back().PeriodStart != periodStart)
        {
            HtfCandle hc;
            hc.PeriodStart = periodStart;
            hc.StartBar = hc.EndBar = idx;
            hc.Open = o;
            if (!isLive) { hc.BaseHigh = h; hc.BaseLow = l; }
            else         { hc.BaseHigh = -1e18; hc.BaseLow = 1e18; }
            hc.High = h; hc.Low = l; hc.Close = c;
            list.push_back(hc);
        }
        else
        {
            HtfCandle& hc = list.back();
            hc.EndBar = idx;
            if (!isLive)
            {
                hc.BaseHigh = std::max(hc.BaseHigh, h);
                hc.BaseLow  = std::min(hc.BaseLow,  l);
                hc.High = hc.BaseHigh;
                hc.Low  = hc.BaseLow;
            }
            else
            {
                hc.High = std::max(hc.BaseHigh, h);
                hc.Low  = std::min(hc.BaseLow,  l);
            }
            hc.Close = c;
        }
    }

    struct Seg { int xL = 0, xR = 0; uint32_t color = 0; };

    void BuildRowSegsRightScaled(uint64_t askV, uint64_t bidV, double ratio, int anchorX, int maxW,
                                 int deltaMode, uint32_t buyCol, uint32_t sellCol, Seg outSegs[2], int& outCnt)
    {
        outCnt = 0;
        const uint64_t totV = askV + bidV;
        if (totV == 0 || ratio <= 0.0 || maxW <= 0) return;
        const int totPx = std::max(1, std::min(maxW, (int)(ratio * (double)maxW + 0.5)));
        if (deltaMode == 0)
        {
            outSegs[0] = { anchorX, anchorX + totPx, (askV >= bidV) ? buyCol : sellCol };
            outCnt = 1;
            return;
        }
        const int sellPx = std::max(0, std::min(totPx, (int)((double)bidV / (double)totV * (double)totPx + 0.5)));
        const int buyPx  = totPx - sellPx;
        if (sellPx > 0) outSegs[outCnt++] = { anchorX, anchorX + sellPx, sellCol };
        if (buyPx > 0)  outSegs[outCnt++] = { anchorX + sellPx, anchorX + totPx, buyCol };
    }

    void DrawRect(SCStudyInterfaceRef sc, int xL, int yT, int xR, int yB, uint32_t col)
    {
        if (xR <= xL) return;
        if (yB < yT) std::swap(yT, yB);
        n_ACSIL::s_GraphicsBrush brush;
        brush.m_BrushType = n_ACSIL::s_GraphicsBrush::BRUSH_TYPE_SOLID;
        brush.m_BrushColor.SetRGB(ColorR(col), ColorG(col), ColorB(col));
        sc.Graphics.SetBrush(brush);
        n_ACSIL::s_GraphicsPen pen;
        pen.m_PenColor.SetRGB(ColorR(col), ColorG(col), ColorB(col));
        pen.m_PenStyle = n_ACSIL::s_GraphicsPen::e_PenStyle::PEN_STYLE_SOLID;
        pen.m_Width = 1;
        sc.Graphics.SetPen(pen);
        sc.Graphics.DrawRectangle(xL, yT, xR, std::max(yT + 1, yB));
    }

    void DrawDot(SCStudyInterfaceRef sc, int cx, int cy, int r, uint32_t col, bool hollow, uint32_t bgCol)
    {
        if (r <= 0) return;
        n_ACSIL::s_GraphicsPen pen;
        pen.m_PenColor.SetRGB(ColorR(col), ColorG(col), ColorB(col));
        pen.m_PenStyle = n_ACSIL::s_GraphicsPen::e_PenStyle::PEN_STYLE_SOLID;
        pen.m_Width = 1;
        sc.Graphics.SetPen(pen);
        if (r == 1)
        {
            for (int dy = -1; dy <= 1; ++dy) { sc.Graphics.MoveTo(cx - 1, cy + dy); sc.Graphics.LineTo(cx + 2, cy + dy); }
            if (hollow) { pen.m_PenColor.SetRGB(ColorR(bgCol), ColorG(bgCol), ColorB(bgCol)); sc.Graphics.SetPen(pen); sc.Graphics.MoveTo(cx, cy); sc.Graphics.LineTo(cx + 1, cy); }
            return;
        }
        const double R2 = ((double)r + 0.35) * ((double)r + 0.35);
        for (int dy = -r; dy <= r; ++dy)
        {
            const double rem = R2 - (double)(dy * dy);
            const int dx = (rem > 0.0) ? (int)std::floor(std::sqrt(rem)) : 0;
            sc.Graphics.MoveTo(cx - dx, cy + dy); sc.Graphics.LineTo(cx + dx + 1, cy + dy);
        }
        if (hollow)
        {
            const int ir = r - 1;
            const double iR2 = ((double)ir + 0.25) * ((double)ir + 0.25);
            pen.m_PenColor.SetRGB(ColorR(bgCol), ColorG(bgCol), ColorB(bgCol));
            sc.Graphics.SetPen(pen);
            for (int dy = -ir; dy <= ir; ++dy)
            {
                const double rem = iR2 - (double)(dy * dy);
                const int dx = (rem > 0.0) ? (int)std::floor(std::sqrt(rem)) : 0;
                sc.Graphics.MoveTo(cx - dx, cy + dy); sc.Graphics.LineTo(cx + dx + 1, cy + dy);
            }
        }
    }

    SubgraphLineStyles IndexToStyle(int idx)
    {
        if (idx == 1) return LINESTYLE_DASH;
        if (idx == 2) return LINESTYLE_DOT;
        return LINESTYLE_SOLID;
    }

    SubgraphLineStyles MacroSdStyleToSubgraph(int idx)
    {
        if (idx == 0) return LINESTYLE_DOT;
        if (idx == 1) return LINESTYLE_DASH;
        return LINESTYLE_SOLID;
    }

    bool ClipLineToRect(double& x0, double& y0, double& x1, double& y1, double rL, double rT, double rR, double rB)
    {
        double t0 = 0.0, t1 = 1.0;
        const double dx = x1 - x0, dy = y1 - y0;
        auto clip = [&](double p, double q) -> bool {
            if (std::fabs(p) < 1e-12) return (q >= 0.0);
            const double r = q / p;
            if (p < 0.0) { if (r > t1) return false; if (r > t0) t0 = r; }
            else         { if (r < t0) return false; if (r < t1) t1 = r; }
            return true;
        };
        if (!clip(-dx, x0 - rL) || !clip(dx, rR - x0) || !clip(-dy, y0 - rT) || !clip(dy, rB - y0)) return false;
        const double nx0 = x0 + t0 * dx, ny0 = y0 + t0 * dy;
        const double nx1 = x0 + t1 * dx, ny1 = y0 + t1 * dy;
        x0 = nx0; y0 = ny0; x1 = nx1; y1 = ny1;
        return true;
    }

    void DrawStyledSegment(SCStudyInterfaceRef sc, double x0, double y0, double x1, double y1,
                           SubgraphLineStyles style, double& phase)
    {
        if (style == LINESTYLE_SOLID || style == LINESTYLE_UNSET)
        {
            sc.Graphics.MoveTo((int)std::llround(x0), (int)std::llround(y0));
            sc.Graphics.LineTo((int)std::llround(x1), (int)std::llround(y1));
            return;
        }
        const double dx = x1 - x0, dy = y1 - y0;
        const double len = std::hypot(dx, dy);
        if (len < 0.25) return;

        const double onLen  = (style == LINESTYLE_DOT) ? 2.0 : 6.0;
        const double offLen = (style == LINESTYLE_DOT) ? 3.0 : 4.0;
        const double period = onLen + offLen;

        double dist = 0.0;
        while (dist < len)
        {
            const double p = std::fmod(phase, period);
            if (p < onLen)
            {
                const double step = std::min(len - dist, onLen - p);
                const double tA = dist / len, tB = (dist + step) / len;
                sc.Graphics.MoveTo((int)std::llround(x0 + dx * tA), (int)std::llround(y0 + dy * tA));
                sc.Graphics.LineTo((int)std::llround(x0 + dx * tB), (int)std::llround(y0 + dy * tB));
                dist += step; phase += step;
            }
            else
            {
                const double step = std::min(len - dist, period - p);
                dist += step; phase += step;
            }
        }
        phase = std::fmod(phase, period);
    }

    void DrawMatchedHLine(SCStudyInterfaceRef sc, int xL, int xR, int y, int width, SubgraphLineStyles sgStyle, uint32_t col)
    {
        if (xR <= xL) return;
        const int w = std::max(1, std::min(width, 10));
        const int yStart = y - (w / 2);
        n_ACSIL::s_GraphicsPen pen;
        pen.m_PenColor.SetRGB(ColorR(col), ColorG(col), ColorB(col));
        pen.m_PenStyle = n_ACSIL::s_GraphicsPen::e_PenStyle::PEN_STYLE_SOLID;
        pen.m_Width = 1;
        sc.Graphics.SetPen(pen);

        auto drawSeg = [&](int sxL, int sxR) {
            if (sxR <= sxL) return;
            for (int dy = 0; dy < w; ++dy) { sc.Graphics.MoveTo(sxL, yStart + dy); sc.Graphics.LineTo(sxR, yStart + dy); }
        };
        if (sgStyle == LINESTYLE_SOLID || sgStyle == LINESTYLE_UNSET) { drawSeg(xL, xR); return; }

        int pat[6] = { 0 }, patLen = 0;
        const int dotPx = (w > 1) ? 2 : 1;
        if (sgStyle == LINESTYLE_DASH)         { pat[0] = 6; pat[1] = 4; patLen = 2; }
        else if (sgStyle == LINESTYLE_DOT)     { pat[0] = dotPx; pat[1] = 3; patLen = 2; }
        else if (sgStyle == LINESTYLE_DASHDOT) { pat[0] = 6; pat[1] = 3; pat[2] = dotPx; pat[3] = 3; patLen = 4; }
        else                                   { pat[0] = 6; pat[1] = 3; pat[2] = dotPx; pat[3] = 3; pat[4] = dotPx; pat[5] = 3; patLen = 6; }

        int x = xL, idx = 0;
        while (x < xR)
        {
            const int segEnd = std::min(xR, x + pat[idx]);
            if ((idx % 2) == 0) drawSeg(x, segEnd);
            x = segEnd; idx = (idx + 1) % patLen;
        }
    }

    void DrawMatchedVLine(SCStudyInterfaceRef sc, int x, int yT, int yB, int width, SubgraphLineStyles sgStyle, uint32_t col)
    {
        if (yB < yT) std::swap(yT, yB);
        const int w = std::max(1, std::min(width, 6));
        const int xStart = x - (w / 2);
        n_ACSIL::s_GraphicsPen pen;
        pen.m_PenColor.SetRGB(ColorR(col), ColorG(col), ColorB(col));
        pen.m_PenStyle = n_ACSIL::s_GraphicsPen::e_PenStyle::PEN_STYLE_SOLID;
        pen.m_Width = 1;
        sc.Graphics.SetPen(pen);

        auto drawSeg = [&](int syT, int syB) {
            if (syB < syT) return;
            for (int dx = 0; dx < w; ++dx) { sc.Graphics.MoveTo(xStart + dx, syT); sc.Graphics.LineTo(xStart + dx, syB + 1); }
        };
        if (sgStyle == LINESTYLE_SOLID || sgStyle == LINESTYLE_UNSET) { drawSeg(yT, yB); return; }

        const int onPx  = (sgStyle == LINESTYLE_DOT) ? ((w > 1) ? 2 : 1) : 6;
        const int offPx = (sgStyle == LINESTYLE_DOT) ? 3 : 4;
        int y = yT;
        while (y <= yB)
        {
            drawSeg(y, std::min(yB, y + onPx - 1));
            y += onPx + offPx;
        }
    }

    void DrawVLine(SCStudyInterfaceRef sc, int x, int yT, int yB, int thick, uint32_t col)
    {
        DrawMatchedVLine(sc, x, yT, yB, thick, LINESTYLE_SOLID, col);
    }

    void SetSmallFont(SCStudyInterfaceRef sc, int fontPt, bool bold = false)
    {
        n_ACSIL::s_GraphicsFont font;
        font.m_FaceName = "Arial";
        font.m_Height   = std::max(6, fontPt);
        font.m_Weight   = bold ? FW_BOLD : FW_NORMAL;
        sc.Graphics.SetTextFont(font);
        sc.Graphics.SetBackgroundMode(TRANSPARENT);
    }

    void DrawColoredTextAligned(SCStudyInterfaceRef sc, const SCString& text, int x, int y, uint32_t col, UINT alignFlags)
    {
        sc.Graphics.SetTextAlign(TA_NOUPDATECP | alignFlags | TA_TOP);
        n_ACSIL::s_GraphicsColor txtCol;
        txtCol.SetRGB(ColorR(col), ColorG(col), ColorB(col));
        sc.Graphics.SetTextColor(txtCol);
        sc.Graphics.DrawTextAt(text, x, y);
    }

    SCString FormatCompactDelta(int64_t d)
    {
        SCString s;
        const int64_t a = (d < 0) ? -d : d;
        if (a >= 10000)     s.Format("%+.0fk", (double)d / 1000.0);
        else if (a >= 1000) s.Format("%+.1fk", (double)d / 1000.0);
        else if (d == 0)    s = "0";
        else                s.Format("%+lld", (long long)d);
        return s;
    }

    // Hollow HTF Candle Outlines (Daily, Weekly, Monthly) framing intraday clusters
    void DrawHtfCandleOutlines(SCStudyInterfaceRef sc, const std::vector<HtfCandle>& candles,
                               int colorMode, uint32_t tfCol, uint32_t bullCol, uint32_t bearCol,
                               double opacity, int lineWidth, SubgraphLineStyles style, int insetPx,
                               uint32_t bgCol, int firstVis, int lastVis, int halfBarPx,
                               int rLeft, int rRight, int rTop, int rBot)
    {
        if (candles.empty()) return;
        for (const auto& c : candles)
        {
            if (c.EndBar < firstVis || c.StartBar > lastVis || c.StartBar < 0 || c.EndBar >= sc.ArraySize) continue;

            const int cxS = sc.BarIndexToXPixelCoordinate(c.StartBar);
            const int cxE = sc.BarIndexToXPixelCoordinate(c.EndBar);
            int rawXL = (c.StartBar > 0) ? ((sc.BarIndexToXPixelCoordinate(c.StartBar - 1) + cxS) / 2) : (cxS - halfBarPx);
            int rawXR = (c.EndBar + 1 < sc.ArraySize) ? ((cxE + sc.BarIndexToXPixelCoordinate(c.EndBar + 1)) / 2) : (cxE + halfBarPx);
            if (rawXR - rawXL >= (insetPx * 2 + 4)) { rawXL += insetPx; rawXR -= insetPx; }
            if (rawXR < rLeft || rawXL > rRight) continue;

            const int yO = sc.RegionValueToYPixelCoordinate((float)c.Open,  sc.GraphRegion);
            const int yC = sc.RegionValueToYPixelCoordinate((float)c.Close, sc.GraphRegion);
            int yHi = sc.RegionValueToYPixelCoordinate((float)c.High, sc.GraphRegion);
            int yLo = sc.RegionValueToYPixelCoordinate((float)c.Low,  sc.GraphRegion);
            if (yLo < yHi) std::swap(yHi, yLo);
            if (yLo < rTop || yHi > rBot) continue;

            const int yBT = std::min(yO, yC);
            const int yBB = std::max(yO, yC);
            const uint32_t baseCol = (colorMode == 1) ? tfCol : ((c.Close >= c.Open) ? bullCol : bearCol);
            const uint32_t col     = BlendRGB(baseCol, bgCol, opacity);

            const int xMid = (rawXL + rawXR) / 2;
            if (xMid >= rLeft && xMid <= rRight)
            {
                if (yBT > yHi && yBT >= rTop && yHi <= rBot)
                    DrawMatchedVLine(sc, xMid, std::max(rTop, yHi), std::min(rBot, yBT), 1, style, col);
                if (yLo > yBB && yLo >= rTop && yBB <= rBot)
                    DrawMatchedVLine(sc, xMid, std::max(rTop, yBB), std::min(rBot, yLo), 1, style, col);
            }

            const int cxL = std::max(rLeft, rawXL);
            const int cxR = std::min(rRight, rawXR);
            if (cxR > cxL)
            {
                if (yBT >= rTop && yBT <= rBot) DrawMatchedHLine(sc, cxL, cxR, yBT, lineWidth, style, col);
                if (yBB >= rTop && yBB <= rBot && yBB != yBT) DrawMatchedHLine(sc, cxL, cxR, yBB, lineWidth, style, col);
            }
            if (yBB >= rTop && yBT <= rBot)
            {
                const int cyT = std::max(rTop, yBT), cyB = std::min(rBot, yBB);
                if (rawXL >= rLeft && rawXL <= rRight) DrawMatchedVLine(sc, rawXL, cyT, cyB, lineWidth, style, col);
                if (rawXR >= rLeft && rawXR <= rRight) DrawMatchedVLine(sc, rawXR, cyT, cyB, lineWidth, style, col);
            }
        }
    }

    // 1-Tick Native Profile Renderer (Zero Aggregation)
    void DrawRightFacingProfile(SCStudyInterfaceRef sc, const FlatProfile& prof, const ProfileLevels& lvl,
                                int anchorX, int maxW, int deltaMode, int scaleMode,
                                double alpha, uint32_t bgCol, const ProfilePalette& pal, double tickSize,
                                double visHiPx, double visLoPx, double pxPerTick,
                                bool drawOnProfileLines, bool includeVwapLine,
                                const char* bottomLabel, int profFontPt, double pxPerPt,
                                int rLeft, int rRight, int rTop, int rBot)
    {
        if (maxW <= 0 || prof.TotalVol == 0 || prof.Bins.empty() || tickSize <= 0.0) return;
        const int pXMax = anchorX + maxW;
        if (pXMax <= rLeft || anchorX >= rRight) return;

        // Subtle left vertical base spine for each right-facing profile
        if (anchorX >= rLeft && anchorX <= rRight)
            DrawVLine(sc, anchorX, rTop, rBot, 1, BlendRGB(pal.EdgeCol, bgCol, 0.28));

        const uint32_t buyR  = BlendRGB(pal.BuyCol,  bgCol, alpha);
        const uint32_t sellR = BlendRGB(pal.SellCol, bgCol, alpha);

        auto drawBarRow = [&](int yT, int yB, uint64_t askV, uint64_t bidV, double ratio)
        {
            if (yB < yT) return;
            Seg segs[2]; int nSeg = 0;
            BuildRowSegsRightScaled(askV, bidV, ratio, anchorX, maxW, deltaMode, buyR, sellR, segs, nSeg);
            for (int k = 0; k < nSeg; ++k)
                DrawRect(sc, std::max(rLeft, segs[k].xL), yT, std::min(rRight, segs[k].xR), yB, segs[k].color);
            if (nSeg > 0)
            {
                const int xEnd  = segs[nSeg - 1].xR;
                const int totPx = xEnd - anchorX;
                const int capW  = (totPx >= 6) ? 2 : ((totPx >= 3) ? 1 : 0);
                if (capW > 0)
                    DrawRect(sc, std::max(rLeft, xEnd - capW), yT, std::min(rRight, xEnd), yB, pal.EdgeCol);
            }
        };

        if (pxPerTick < 1.0)
        {
            // Vertically compressed 1-tick rendering: keep strongest single 1-tick bin per pixel row (zero aggregation, zero comb-spiking)
            uint64_t fullMaxV = 0, visMaxV = 0;
            std::map<int, TickVol> pxRows;
            for (size_t i = 0; i < prof.Bins.size(); ++i)
            {
                const TickVol& tv = prof.Bins[i];
                const uint64_t tot = tv.AskVol + tv.BidVol;
                if (tot == 0) continue;
                fullMaxV = std::max(fullMaxV, tot);
                const double px = (double)(prof.MinTick + (int)i) * tickSize;
                if (px < visLoPx - tickSize || px > visHiPx + tickSize) continue;
                const int rowY = sc.RegionValueToYPixelCoordinate((float)px, sc.GraphRegion);
                if (rowY < rTop || rowY > rBot) continue;
                visMaxV = std::max(visMaxV, tot);
                TickVol& best = pxRows[rowY];
                if (tot > (best.AskVol + best.BidVol)) best = tv;
            }
            const uint64_t maxV = (scaleMode == 1 && visMaxV > 0) ? visMaxV : fullMaxV;
            if (maxV > 0)
            {
                for (const auto& kv : pxRows)
                {
                    const uint64_t tot = kv.second.AskVol + kv.second.BidVol;
                    if (tot > 0) drawBarRow(kv.first, kv.first + 1, kv.second.AskVol, kv.second.BidVol, (double)tot / (double)maxV);
                }
            }
        }
        else
        {
            // Exact 1-tick rows
            const int minTick = prof.MinTick;
            const int maxTick = prof.MinTick + (int)prof.Bins.size() - 1;
            uint64_t fullMaxV = 0;
            for (size_t i = 0; i < prof.Bins.size(); ++i)
                fullMaxV = std::max(fullMaxV, prof.Bins[i].AskVol + prof.Bins[i].BidVol);

            const int visStartT = std::max(minTick, (int)std::floor(visLoPx / tickSize) - 1);
            const int visEndT   = std::min(maxTick, (int)std::ceil(visHiPx / tickSize) + 1);

            uint64_t visMaxV = 0;
            for (int t = visStartT; t <= visEndT; ++t)
            {
                const TickVol& tv = prof.Bins[(size_t)(t - minTick)];
                visMaxV = std::max(visMaxV, tv.AskVol + tv.BidVol);
            }

            const uint64_t maxV = (scaleMode == 1 && visMaxV > 0) ? visMaxV : fullMaxV;
            if (maxV > 0)
            {
                for (int t = visStartT; t <= visEndT; ++t)
                {
                    const TickVol& tv = prof.Bins[(size_t)(t - minTick)];
                    const uint64_t tot = tv.AskVol + tv.BidVol;
                    if (tot == 0) continue;
                    const double loPx = ((double)t - 0.5) * tickSize;
                    const double hiPx = ((double)t + 0.5) * tickSize;
                    int yT = sc.RegionValueToYPixelCoordinate((float)hiPx, sc.GraphRegion);
                    int yB = sc.RegionValueToYPixelCoordinate((float)loPx, sc.GraphRegion);
                    if (yB < yT) std::swap(yT, yB);
                    if (yB < rTop || yT > rBot) continue;
                    yT = std::max(rTop, yT);
                    yB = std::min(rBot, yB);
                    drawBarRow(yT, yB, tv.AskVol, tv.BidVol, (double)tot / (double)maxV);
                }
            }
        }

        if (drawOnProfileLines)
        {
            const int cxL = std::max(rLeft, anchorX), cxR = std::min(rRight, pXMax);
            if (cxR > cxL)
            {
                if (lvl.HasLevels)
                {
                    const int yVah = sc.RegionValueToYPixelCoordinate((float)lvl.Vah, sc.GraphRegion);
                    const int yVal = sc.RegionValueToYPixelCoordinate((float)lvl.Val, sc.GraphRegion);
                    const int yPoc = sc.RegionValueToYPixelCoordinate((float)lvl.Poc, sc.GraphRegion);
                    if (yVah >= rTop && yVah <= rBot) DrawMatchedHLine(sc, cxL, cxR, yVah, 1, LINESTYLE_DASH, pal.VaCol);
                    if (yVal >= rTop && yVal <= rBot) DrawMatchedHLine(sc, cxL, cxR, yVal, 1, LINESTYLE_DASH, pal.VaCol);
                    if (yPoc >= rTop && yPoc <= rBot) DrawMatchedHLine(sc, cxL, cxR, yPoc, 2, LINESTYLE_DASH, pal.PocCol);
                }
                if (includeVwapLine && lvl.Vwap > 0.0)
                {
                    const int yVw = sc.RegionValueToYPixelCoordinate((float)lvl.Vwap, sc.GraphRegion);
                    if (yVw >= rTop && yVw <= rBot) DrawMatchedHLine(sc, cxL, cxR, yVw, 2, LINESTYLE_SOLID, pal.VwapCol);
                }
            }
        }

        if (bottomLabel && bottomLabel[0] != '\0')
        {
            SCString lbl(bottomLabel); SetSmallFont(sc, profFontPt, true);
            const int realLblH = std::max(8, (int)std::ceil((double)profFontPt * pxPerPt));
            const int realLblW = std::max(12, lbl.GetLength() * std::max(5, (int)std::ceil((double)realLblH * 0.68)));
            const int yPos = std::max(rTop + 2, rBot - realLblH - 4);
            const int xPos = std::max(rLeft + 2, anchorX + 3);
            if (xPos < rRight - 8)
            {
                DrawRect(sc, std::max(rLeft, xPos - 2), std::max(rTop, yPos - 1),
                         std::min(rRight, xPos + realLblW + 2), std::min(rBot, yPos + realLblH + 2), bgCol);
                DrawColoredTextAligned(sc, lbl, xPos, yPos, pal.LblCol, TA_LEFT);
            }
        }
    }

    // Developing VA (1px Dashed) & POC (2px Dashed) Stair-Step Renderer in matching timeframe color
    void DrawDevelopingLevels(SCStudyInterfaceRef sc, const std::vector<BarDevLevels>& series,
                              const ProfilePalette& pal, int firstVis, int lastVis, int halfBarPx,
                              int rLeft, int rRight, int rTop, int rBot)
    {
        if (series.empty()) return;
        const int drawStart = std::max(0, firstVis - 1);
        const int drawEnd   = std::min((int)series.size() - 1, lastVis);
        if (drawEnd < drawStart) return;

        auto drawStair = [&](int fieldIdx, uint32_t col, int width)
        {
            bool haveRun = false; int runY = 0, runXL = 0, runXR = 0;
            auto flushRun = [&]()
            {
                if (!haveRun) return;
                const int cxL = std::max(rLeft, runXL), cxR = std::min(rRight, runXR);
                if (cxR > cxL && runY >= rTop && runY <= rBot) DrawMatchedHLine(sc, cxL, cxR, runY, width, LINESTYLE_DASH, col);
                haveRun = false;
            };

            for (int idx = drawStart; idx <= drawEnd; ++idx)
            {
                const BarDevLevels& d = series[(size_t)idx];
                if (!d.Valid) { flushRun(); continue; }
                const float val = (fieldIdx == 0) ? d.Poc : ((fieldIdx == 1) ? d.Vah : d.Val);
                if (val <= 0.0f) { flushRun(); continue; }

                const int y  = sc.RegionValueToYPixelCoordinate(val, sc.GraphRegion);
                const int cx = sc.BarIndexToXPixelCoordinate(idx);
                const int xL = (idx > 0) ? ((sc.BarIndexToXPixelCoordinate(idx - 1) + cx) / 2) : (cx - halfBarPx);
                const int xR = (idx + 1 < sc.ArraySize) ? ((cx + sc.BarIndexToXPixelCoordinate(idx + 1)) / 2) : cx;

                if (haveRun)
                {
                    if (y == runY) { if (xR > runXR) runXR = xR; }
                    else
                    {
                        const int joinX = std::max(runXR, xL), prevY = runY;
                        runXR = joinX; flushRun();
                        if (joinX >= rLeft && joinX <= rRight)
                        {
                            const int vyT = std::max(rTop, std::min(prevY, y)), vyB = std::min(rBot, std::max(prevY, y));
                            if (vyB >= vyT) DrawMatchedVLine(sc, joinX, vyT, vyB, width, LINESTYLE_DASH, col);
                        }
                        haveRun = true; runY = y; runXL = joinX; runXR = std::max(joinX + 1, xR);
                    }
                }
                else
                {
                    haveRun = true; runY = y; runXL = xL; runXR = std::max(xL + 1, xR);
                }
            }
            flushRun();
        };

        drawStair(1, pal.VaCol,  1);
        drawStair(2, pal.VaCol,  1);
        drawStair(0, pal.PocCol, 2);
    }

    // Exact Persistent VWAP (2px Solid) + +/- 1..5 SD Bands (1px Solid Muted), cleanly broken at period resets
    void DrawVwapAndBands(SCStudyInterfaceRef sc,
                          const std::vector<BarVwapSD>& series, const std::vector<BarSubVwap>& subSeries,
                          bool showVwap, bool showSD,
                          const char* tagPrefix, const ProfilePalette& pal, const RenderConfig& cfg,
                          int firstVis, int lastVis, int halfBarPx,
                          int rLeft, int rRight, int rTop, int rBot, std::vector<RightTag>& outTags)
    {
        if ((!showVwap && !showSD) || series.empty()) return;

        const int drawStart = std::max(0, firstVis - 1);
        const int drawEnd   = std::min((int)series.size() - 1, lastVis + 1);
        const int liveIdx   = sc.ArraySize - 1;
        const int sdCount   = std::max(1, std::min(5, cfg.MacroSDCount));
        const double baseSdAlpha = std::max(0.10, std::min(1.0, cfg.MacroSDOpacity / 100.0));
        const SubgraphLineStyles sdStyle = MacroSdStyleToSubgraph(cfg.MacroSDStyle);
        const uint32_t sdCol = (cfg.MacroSDOpacity >= 100) ? pal.VwapCol : BlendRGB(pal.VwapCol, cfg.ChartBg, baseSdAlpha);

        struct VisPt { double x = 0.0; float vwap = 0.0f, sd = 0.0f; int periodId = 0; };
        std::vector<VisPt> pts; pts.reserve(2048);

        for (int idx = drawStart; idx <= drawEnd; ++idx)
        {
            const BarVwapSD& s = series[(size_t)idx];
            if (!s.Valid || s.Vwap <= 0.0f) continue;

            const bool useSub = (cfg.UseSubBarVwap != 0) && (idx < (int)subSeries.size())
                             && subSeries[(size_t)idx].Built && !subSeries[(size_t)idx].Pts.empty()
                             && subSeries[(size_t)idx].PeriodId == s.PeriodId;
            if (useSub)
            {
                const BarSubVwap& sub = subSeries[(size_t)idx];
                const double cx = (double)sc.BarIndexToXPixelCoordinate(idx);
                const double xL = (idx > 0) ? (0.5 * ((double)sc.BarIndexToXPixelCoordinate(idx - 1) + cx)) : (cx - (double)halfBarPx);
                const double xR = (idx + 1 < sc.ArraySize) ? (0.5 * (cx + (double)sc.BarIndexToXPixelCoordinate(idx + 1))) : (cx + (double)halfBarPx);
                const double maxF = (idx == liveIdx) ? (double)sub.Pts.back().Frac : 1.0;
                for (const auto& pt : sub.Pts)
                {
                    if (pt.Vwap <= 0.0f) continue;
                    const double vx = (idx == liveIdx)
                        ? ((maxF > 1e-4) ? (xL + ((double)pt.Frac / maxF) * (cx - xL)) : cx)
                        : (xL + (double)pt.Frac * (xR - xL));
                    if (!pts.empty() && pts.back().periodId == s.PeriodId && std::fabs(pts.back().x - vx) < 0.75)
                    {
                        pts.back().vwap = pt.Vwap; pts.back().sd = pt.SD;
                    }
                    else pts.push_back({ vx, pt.Vwap, pt.SD, s.PeriodId });
                }
            }
            else
            {
                const double cx = (double)sc.BarIndexToXPixelCoordinate(idx);
                const bool prevSame = (idx > 0 && series[(size_t)(idx - 1)].Valid && series[(size_t)(idx - 1)].PeriodId == s.PeriodId);
                const bool nextSame = (idx + 1 < (int)series.size() && series[(size_t)(idx + 1)].Valid && series[(size_t)(idx + 1)].PeriodId == s.PeriodId);

                if (!prevSame && !nextSame)
                {
                    const double xL = (idx > 0) ? (0.5 * ((double)sc.BarIndexToXPixelCoordinate(idx - 1) + cx)) : (cx - (double)halfBarPx);
                    const double xR = (idx + 1 < sc.ArraySize) ? (0.5 * (cx + (double)sc.BarIndexToXPixelCoordinate(idx + 1))) : (cx + (double)halfBarPx);
                    pts.push_back({ xL, s.Vwap, s.SD, s.PeriodId });
                    pts.push_back({ std::max(xL + 1.0, xR), s.Vwap, s.SD, s.PeriodId });
                }
                else
                {
                    if (!pts.empty() && pts.back().periodId == s.PeriodId && std::fabs(pts.back().x - cx) < 0.75)
                    {
                        pts.back().vwap = s.Vwap; pts.back().sd = s.SD;
                    }
                    else pts.push_back({ cx, s.Vwap, s.SD, s.PeriodId });
                }
            }
        }

        auto drawCurve = [&](double mult, uint32_t col, int width, SubgraphLineStyles style)
        {
            if (pts.size() < 2) return;
            n_ACSIL::s_GraphicsPen pen;
            pen.m_PenColor.SetRGB(ColorR(col), ColorG(col), ColorB(col));
            pen.m_PenStyle = n_ACSIL::s_GraphicsPen::e_PenStyle::PEN_STYLE_SOLID;
            pen.m_Width = std::max(1, width);
            sc.Graphics.SetPen(pen);

            bool havePrev = false;
            int prevPid = -1;
            double px0 = 0.0, py0 = 0.0, phase = 0.0;
            for (const auto& p : pts)
            {
                const float val = p.vwap + (float)(mult * (double)p.sd);
                const double cx = p.x, cy = (double)sc.RegionValueToYPixelCoordinate(val, sc.GraphRegion);
                if (havePrev && p.periodId == prevPid)
                {
                    double sx0 = px0, sy0 = py0, sx1 = cx, sy1 = cy;
                    if (ClipLineToRect(sx0, sy0, sx1, sy1, (double)rLeft, (double)rTop, (double)rRight, (double)rBot))
                        DrawStyledSegment(sc, sx0, sy0, sx1, sy1, style, phase);
                }
                else
                {
                    phase = 0.0;
                }
                px0 = cx; py0 = cy; prevPid = p.periodId; havePrev = true;
            }
        };

        if (showSD)
        {
            for (int k = 1; k <= sdCount; ++k)
            {
                drawCurve( (double)k, sdCol, 1, sdStyle);
                drawCurve(-(double)k, sdCol, 1, sdStyle);
            }
        }
        if (showVwap) drawCurve(0.0, pal.VwapCol, 2, LINESTYLE_SOLID);

        // Only extend to right edge & tag if the current live bar is active (prevents extending hidden roll-month M VWAP)
        if (liveIdx >= 0 && liveIdx < (int)series.size() && series[(size_t)liveIdx].Valid && series[(size_t)liveIdx].Vwap > 0.0f)
        {
            const BarVwapSD& lastPt = series[(size_t)liveIdx];
            const int xExtStart = std::max(rLeft, sc.BarIndexToXPixelCoordinate(liveIdx));
            const int xExtEnd   = rRight - 2;
            if (xExtEnd > xExtStart)
            {
                if (showSD && lastPt.SD > 0.0f)
                {
                    for (int k = 1; k <= sdCount; ++k)
                    {
                        const double upV = (double)lastPt.Vwap + (double)k * (double)lastPt.SD;
                        const double dnV = (double)lastPt.Vwap - (double)k * (double)lastPt.SD;
                        const int yUp = sc.RegionValueToYPixelCoordinate((float)upV, sc.GraphRegion);
                        const int yDn = sc.RegionValueToYPixelCoordinate((float)dnV, sc.GraphRegion);
                        if (yUp >= rTop && yUp <= rBot)
                        {
                            DrawMatchedHLine(sc, xExtStart, xExtEnd, yUp, 1, sdStyle, sdCol);
                            if (cfg.ShowRightLabels && cfg.ShowMacroSDLabels) { RightTag t; t.yTarget = yUp; t.col = sdCol; t.text.Format("%s+%d %.*f", tagPrefix, k, cfg.PriceDecimals, upV); outTags.push_back(t); }
                        }
                        if (yDn >= rTop && yDn <= rBot)
                        {
                            DrawMatchedHLine(sc, xExtStart, xExtEnd, yDn, 1, sdStyle, sdCol);
                            if (cfg.ShowRightLabels && cfg.ShowMacroSDLabels) { RightTag t; t.yTarget = yDn; t.col = sdCol; t.text.Format("%s-%d %.*f", tagPrefix, k, cfg.PriceDecimals, dnV); outTags.push_back(t); }
                        }
                    }
                }
                if (showVwap)
                {
                    const int yVw = sc.RegionValueToYPixelCoordinate(lastPt.Vwap, sc.GraphRegion);
                    if (yVw >= rTop && yVw <= rBot)
                    {
                        DrawMatchedHLine(sc, xExtStart, xExtEnd, yVw, 2, LINESTYLE_SOLID, pal.VwapCol);
                        if (cfg.ShowRightLabels) { RightTag t; t.yTarget = yVw; t.col = pal.VwapCol; t.text.Format("%s VWAP %.*f", tagPrefix, cfg.PriceDecimals, (double)lastPt.Vwap); outTags.push_back(t); }
                    }
                }
            }
        }
    }

    // Two-Pass High-Contrast Candlesticks (zoomed-out fallback)
    void DrawCandles(SCStudyInterfaceRef sc, const RenderConfig& cfg,
                     int barSpacing, int firstVis, int lastVis, int rLeft, int rRight, int rTop, int rBot)
    {
        if (firstVis > lastVis) return;
        const int spacing = std::max(1, barSpacing);
        const int bodyW   = (spacing >= 4) ? std::max(3, (int)std::floor((double)spacing * 0.72)) : ((spacing == 3) ? 2 : 1);

        struct CG { int cx, xL, xR, yHi, yLo, yBT, yBB; bool bull; };
        std::vector<CG> bars; bars.reserve((size_t)(lastVis - firstVis + 1));
        for (int idx = firstVis; idx <= lastVis; ++idx)
        {
            const int cx = sc.BarIndexToXPixelCoordinate(idx);
            const int xL = cx - (bodyW / 2), xR = xL + bodyW;
            if (xR < rLeft || xL > rRight) continue;
            int yHi = sc.RegionValueToYPixelCoordinate((float)sc.High[idx], sc.GraphRegion);
            int yLo = sc.RegionValueToYPixelCoordinate((float)sc.Low[idx],  sc.GraphRegion);
            if (yLo < yHi) std::swap(yHi, yLo);
            if (yLo < rTop || yHi > rBot) continue;
            const int yO = sc.RegionValueToYPixelCoordinate((float)sc.Open[idx],  sc.GraphRegion);
            const int yC = sc.RegionValueToYPixelCoordinate((float)sc.Close[idx], sc.GraphRegion);
            bars.push_back({ cx, xL, xR, yHi, yLo, std::min(yO, yC), std::max(yO, yC), sc.Close[idx] >= sc.Open[idx] });
        }
        if (bars.empty()) return;

        auto drawSide = [&](bool bullSide, uint32_t col)
        {
            const uint32_t wCol = (spacing <= 2) ? BlendRGB(col, cfg.ChartBg, 0.85) : col;
            n_ACSIL::s_GraphicsPen wP; wP.m_PenColor.SetRGB(ColorR(wCol), ColorG(wCol), ColorB(wCol));
            wP.m_PenStyle = n_ACSIL::s_GraphicsPen::e_PenStyle::PEN_STYLE_SOLID; wP.m_Width = 1;
            sc.Graphics.SetPen(wP);
            for (const auto& b : bars)
            {
                if (b.bull != bullSide) continue;
                const int cyHi = std::max(rTop, b.yHi), cyLo = std::min(rBot, b.yLo);
                if (b.cx >= rLeft && b.cx <= rRight && cyLo >= cyHi) { sc.Graphics.MoveTo(b.cx, cyHi); sc.Graphics.LineTo(b.cx, cyLo + 1); }
            }
            n_ACSIL::s_GraphicsBrush bB; bB.m_BrushType = n_ACSIL::s_GraphicsBrush::BRUSH_TYPE_SOLID;
            bB.m_BrushColor.SetRGB(ColorR(col), ColorG(col), ColorB(col)); sc.Graphics.SetBrush(bB);
            n_ACSIL::s_GraphicsPen bP; bP.m_PenColor.SetRGB(ColorR(col), ColorG(col), ColorB(col));
            bP.m_PenStyle = n_ACSIL::s_GraphicsPen::e_PenStyle::PEN_STYLE_SOLID; bP.m_Width = 1; sc.Graphics.SetPen(bP);
            for (const auto& b : bars)
            {
                if (b.bull != bullSide || b.yBB < rTop || b.yBT > rBot) continue;
                const int cxL = std::max(rLeft, b.xL), cxR = std::min(rRight, b.xR);
                const int cyT = std::max(rTop, b.yBT), cyB = std::min(rBot, b.yBB);
                if (cxR > cxL && cyB >= cyT) sc.Graphics.DrawRectangle(cxL, cyT, cxR, std::max(cyT + 1, cyB + 1));
            }
        };
        drawSide(true, cfg.ClusterBuyCol);
        drawSide(false, cfg.ClusterSellCol);
    }

    // 1-Tick Native (No Aggregation) Cluster Bars + Auto-Gated Split O/C Dots + Collision-Safe Net/H/L Delta
    void DrawClusterBars(SCStudyInterfaceRef sc, const AllInOneState* pState, const RenderConfig& cfg,
                         double pxPerPt, double pxPerTick, int barSpacing,
                         int firstVis, int lastVis, int rLeft, int rRight, int rTop, int rBot)
    {
        if (firstVis > lastVis) return;
        const int spacing   = std::max(2, barSpacing);
        const int halfSpace = std::max(1, spacing / 2);

        const bool drawDots    = (cfg.ClusterOCStyle != 3) && (spacing >= 14);
        const bool isSplitMode = (cfg.ClusterOCStyle == 0 || cfg.ClusterOCStyle == 1);
        int dotR = std::max(1, std::min(6, cfg.ClusterOCRadius));
        int splitOff = 0;
        if (drawDots && isSplitMode)
        {
            if (spacing >= (dotR * 4 + 14))     splitOff = dotR + 2;
            else if (spacing >= (dotR * 4 + 8)) splitOff = dotR + 1;
            else                                { dotR = 1; splitOff = 2; }
        }

        int maxHalfGap = std::max(1, (spacing - 2) / 2);
        if (drawDots && isSplitMode && splitOff > 0) maxHalfGap = std::max(1, halfSpace - (splitOff + dotR + 2));
        else if (drawDots && cfg.ClusterOCStyle == 2) maxHalfGap = std::max(1, halfSpace - dotR - 3);
        const int sideMaxW = std::max(1, std::min(maxHalfGap, (int)((double)spacing * (cfg.ClusterWidthPct / 100.0) * 0.5)));

        uint64_t visMaxVol = 0, visMaxAbsDel = 0;
        if (cfg.ClusterScaleMode == 2 && sc.VolumeAtPriceForBars != nullptr)
        {
            for (int idx = firstVis; idx <= lastVis; ++idx)
            {
                const int cnt = sc.VolumeAtPriceForBars->GetSizeAtBarIndex((unsigned int)idx);
                for (int v = 0; v < cnt; ++v)
                {
                    const s_VolumeAtPriceV2* p = nullptr;
                    if (!sc.VolumeAtPriceForBars->GetVAPElementAtIndex((unsigned int)idx, v, &p) || !p) continue;
                    uint64_t a = (uint64_t)p->AskVolume, b = (uint64_t)p->BidVolume, t = (uint64_t)p->Volume;
                    if (a == 0 && b == 0 && t > 0) { a = t / 2; b = t - a; }
                    if (a + b == 0) continue;
                    visMaxVol    = std::max(visMaxVol, a + b);
                    visMaxAbsDel = std::max(visMaxAbsDel, (a >= b) ? (a - b) : (b - a));
                }
            }
        }

        const bool drawDeltaBlock = ((cfg.ShowBarNetDelta != 0) || (cfg.ShowBarMinMaxDelta != 0))
                                    && (spacing >= cfg.DeltaMinSpacingPx);
        if (drawDeltaBlock) SetSmallFont(sc, cfg.ClusterFontPx, false);

        const int realDeltaH     = std::max(8, (int)std::ceil((double)cfg.ClusterFontPx * pxPerPt));
        const int realDeltaCharW = std::max(5, (int)std::ceil((double)realDeltaH * 0.62));
        const int lineH          = realDeltaH + std::max(1, cfg.DeltaRowGapPx);
        const int bottomReserve  = cfg.ShowProfileBottomLabels ? (std::max(8, (int)std::ceil((double)cfg.ProfileLabelFontPx * pxPerPt)) + 8) : 4;

        std::vector<DeltaBox> placedBoxes; placedBoxes.reserve(128);
        std::vector<std::pair<int, TickVol>> barTicks;

        auto drawClusterRow = [&](int cx, int yT, int drawYB,
                                  uint64_t volA, uint64_t volB, double volRatio,
                                  int64_t delVal, double delRatio)
        {
            const uint64_t tot = volA + volB;
            if (tot > 0 && volRatio > 0.0)
            {
                const int volPx = std::max(1, std::min(sideMaxW, (int)(volRatio * (double)sideMaxW + 0.5)));
                const int rxL = cx + 1, rxR = std::min(rRight, rxL + volPx);
                if (cfg.ClusterVolColorMode == 0)
                {
                    DrawRect(sc, rxL, yT, rxR, drawYB, (volA >= volB) ? cfg.ClusterBuyCol : cfg.ClusterSellCol);
                }
                else
                {
                    const int sellPx = std::max(0, std::min(volPx, (int)((double)volB / (double)tot * (double)volPx + 0.5)));
                    const int buyPx  = volPx - sellPx;
                    if (sellPx > 0) DrawRect(sc, rxL, yT, std::min(rRight, rxL + sellPx), drawYB, cfg.ClusterSellCol);
                    if (buyPx > 0)  DrawRect(sc, rxL + sellPx, yT, rxR, drawYB, cfg.ClusterBuyCol);
                }
            }
            if (delVal != 0 && delRatio > 0.0)
            {
                const int delPx = std::max(1, std::min(sideMaxW, (int)(delRatio * (double)sideMaxW + 0.5)));
                const int lxR = cx - 1, lxL = std::max(rLeft, lxR - delPx);
                DrawRect(sc, lxL, yT, lxR, drawYB, (delVal > 0) ? cfg.ClusterBuyCol : cfg.ClusterSellCol);
            }
        };

        for (int idx = firstVis; idx <= lastVis; ++idx)
        {
            const int cx = sc.BarIndexToXPixelCoordinate(idx);
            if (cx + sideMaxW < rLeft || cx - sideMaxW > rRight) continue;

            const int yHigh = std::max(rTop, std::min(rBot, sc.RegionValueToYPixelCoordinate((float)sc.High[idx], sc.GraphRegion)));
            const int yLow  = std::max(rTop, std::min(rBot, sc.RegionValueToYPixelCoordinate((float)sc.Low[idx],  sc.GraphRegion)));
            DrawVLine(sc, cx, yHigh, yLow, 1, cfg.ClusterSpine);

            ExtractBarVAP(sc, idx, barTicks);
            int64_t barNetDelta = 0;

            if (!barTicks.empty())
            {
                if (pxPerTick < 1.0)
                {
                    // Compressed 1-tick rendering: keep strongest single 1-tick vol & strongest single 1-tick delta per pixel row
                    struct PxClusterRow { uint64_t volA = 0, volB = 0, bestAbsDel = 0; int64_t bestDel = 0; };
                    uint64_t barMaxVol = 0, barMaxAbsDel = 0;
                    std::map<int, PxClusterRow> pxRows;

                    for (const auto& it : barTicks)
                    {
                        const uint64_t a = it.second.AskVol, b = it.second.BidVol, tot = a + b;
                        const int64_t d  = (int64_t)a - (int64_t)b;
                        const uint64_t ad = (d >= 0) ? (uint64_t)d : (uint64_t)(-d);
                        barNetDelta  += d;
                        barMaxVol     = std::max(barMaxVol, tot);
                        barMaxAbsDel  = std::max(barMaxAbsDel, ad);

                        const double px = (double)it.first * cfg.TickSize;
                        const int rowY  = sc.RegionValueToYPixelCoordinate((float)px, sc.GraphRegion);
                        if (rowY < rTop || rowY > rBot) continue;

                        PxClusterRow& r = pxRows[rowY];
                        if (tot > (r.volA + r.volB)) { r.volA = a; r.volB = b; }
                        if (ad > r.bestAbsDel)       { r.bestAbsDel = ad; r.bestDel = d; }
                    }

                    const uint64_t volScale = (cfg.ClusterScaleMode == 2 && visMaxVol > 0) ? visMaxVol : barMaxVol;
                    const uint64_t delScale = (cfg.ClusterScaleMode == 1) ? barMaxVol : ((cfg.ClusterScaleMode == 2 && visMaxAbsDel > 0) ? visMaxAbsDel : barMaxAbsDel);

                    if (volScale > 0)
                    {
                        for (const auto& kv : pxRows)
                        {
                            const double vRatio = (double)(kv.second.volA + kv.second.volB) / (double)volScale;
                            const double dRatio = (delScale > 0 && kv.second.bestAbsDel > 0) ? ((double)kv.second.bestAbsDel / (double)delScale) : 0.0;
                            drawClusterRow(cx, kv.first, kv.first + 1, kv.second.volA, kv.second.volB, vRatio, kv.second.bestDel, dRatio);
                        }
                    }
                }
                else
                {
                    // Exact 1-Tick rows
                    uint64_t barMaxVol = 0, barMaxAbsDel = 0;
                    for (const auto& it : barTicks)
                    {
                        const uint64_t a = it.second.AskVol, b = it.second.BidVol;
                        const int64_t d  = (int64_t)a - (int64_t)b;
                        const uint64_t ad = (d >= 0) ? (uint64_t)d : (uint64_t)(-d);
                        barNetDelta  += d;
                        barMaxVol     = std::max(barMaxVol, a + b);
                        barMaxAbsDel  = std::max(barMaxAbsDel, ad);
                    }

                    const uint64_t volScale = (cfg.ClusterScaleMode == 2 && visMaxVol > 0) ? visMaxVol : barMaxVol;
                    const uint64_t delScale = (cfg.ClusterScaleMode == 1) ? barMaxVol : ((cfg.ClusterScaleMode == 2 && visMaxAbsDel > 0) ? visMaxAbsDel : barMaxAbsDel);

                    if (volScale > 0)
                    {
                        for (const auto& it : barTicks)
                        {
                            const uint64_t a = it.second.AskVol, b = it.second.BidVol, tot = a + b;
                            if (tot == 0) continue;

                            const double loPx = ((double)it.first - 0.5) * cfg.TickSize;
                            const double hiPx = ((double)it.first + 0.5) * cfg.TickSize;
                            int yT = sc.RegionValueToYPixelCoordinate((float)hiPx, sc.GraphRegion);
                            int yB = sc.RegionValueToYPixelCoordinate((float)loPx, sc.GraphRegion);
                            if (yB < yT) std::swap(yT, yB);
                            if (yB < rTop || yT > rBot) continue;
                            yT = std::max(rTop, yT);
                            yB = std::min(rBot, yB);
                            if (yB < yT) continue;
                            const int drawYB = std::max(yT + 1, yB);

                            const int64_t d   = (int64_t)a - (int64_t)b;
                            const uint64_t ad = (d >= 0) ? (uint64_t)d : (uint64_t)(-d);
                            drawClusterRow(cx, yT, drawYB, a, b, (double)tot / (double)volScale,
                                           d, (delScale > 0 && ad > 0) ? ((double)ad / (double)delScale) : 0.0);
                        }
                    }
                }
            }
            else barNetDelta = (int64_t)sc.AskVolume[idx] - (int64_t)sc.BidVolume[idx];

            if (drawDeltaBlock)
            {
                const bool hasStats = (idx >= 0 && idx < (int)pState->BarDeltas.size() && pState->BarDeltas[(size_t)idx].Valid);
                const int64_t netVal = hasStats ? pState->BarDeltas[(size_t)idx].NetDelta : barNetDelta;
                const int64_t maxVal = hasStats ? pState->BarDeltas[(size_t)idx].MaxDelta : std::max<int64_t>(0, netVal);
                const int64_t minVal = hasStats ? pState->BarDeltas[(size_t)idx].MinDelta : std::min<int64_t>(0, netVal);

                SCString rows[3]; uint32_t rowCols[3]; int nRows = 0;
                auto dCol = [&](int64_t v) -> uint32_t { return (v > 0) ? cfg.ClusterBuyCol : ((v < 0) ? cfg.ClusterSellCol : RGB(165, 170, 180)); };

                if (cfg.ShowBarNetDelta) { rows[nRows] = FormatCompactDelta(netVal); rowCols[nRows++] = dCol(netVal); }
                if (cfg.ShowBarMinMaxDelta && hasStats)
                {
                    rows[nRows].Format("H%s", FormatCompactDelta(maxVal).GetChars()); rowCols[nRows++] = BlendRGB(dCol(maxVal), RGB(255, 255, 255), 0.25);
                    rows[nRows].Format("L%s", FormatCompactDelta(minVal).GetChars()); rowCols[nRows++] = BlendRGB(dCol(minVal), RGB(255, 255, 255), 0.25);
                }

                if (nRows > 0)
                {
                    int maxW = 0;
                    for (int r = 0; r < nRows; ++r) maxW = std::max(maxW, rows[r].GetLength() * realDeltaCharW);
                    const int halfW = (maxW + 1) / 2, xColL = cx - halfW, xColR = cx + halfW;
                    const int totalH = nRows * lineH, minY = rTop + 2, maxY = rBot - bottomReserve - totalH;

                    if (xColL >= rLeft + 2 && xColR <= rRight - 2 && maxY >= minY)
                    {
                        const int padX = std::max(2, cfg.DeltaHorizGapPx), padY = 4;
                        auto hitBounds = [&](int yCand, int& outYT, int& outYB) -> bool {
                            bool hit = false; outYT = outYB = yCand;
                            const int scanS = std::max(0, (int)placedBoxes.size() - 12);
                            for (int b = (int)placedBoxes.size() - 1; b >= scanS; --b)
                            {
                                const DeltaBox& bx = placedBoxes[(size_t)b];
                                if (xColL - padX < bx.xR && xColR + padX > bx.xL && yCand < bx.yB + padY && (yCand + totalH) > bx.yT - padY)
                                {
                                    if (!hit) { outYT = bx.yT; outYB = bx.yB; hit = true; }
                                    else { outYT = std::min(outYT, bx.yT); outYB = std::max(outYB, bx.yB); }
                                }
                            }
                            return hit;
                        };

                        int yStart = std::max(minY, std::min(maxY, yLow + cfg.DeltaTopOffsetPx));
                        bool clear = false;
                        for (int t = 0; t < 6; ++t)
                        {
                            int hT = 0, hB = 0;
                            if (!hitBounds(yStart, hT, hB)) { clear = true; break; }
                            if (hB + padY <= maxY) yStart = hB + padY; else break;
                        }
                        if (!clear)
                        {
                            int yAbove = std::max(minY, std::min(maxY, yHigh - cfg.DeltaTopOffsetPx - totalH));
                            for (int t = 0; t < 6; ++t)
                            {
                                int hT = 0, hB = 0;
                                if (!hitBounds(yAbove, hT, hB)) { yStart = yAbove; clear = true; break; }
                                if (hT - padY - totalH >= minY) yAbove = hT - padY - totalH; else break;
                            }
                        }

                        if (clear)
                        {
                            for (int r = 0; r < nRows; ++r) DrawColoredTextAligned(sc, rows[r], cx, yStart + r * lineH, rowCols[r], TA_CENTER);
                            placedBoxes.push_back({ xColL, yStart, xColR, yStart + totalH });
                        }
                    }
                }
            }
        }

        if (drawDots)
        {
            const bool hollowOpen = (cfg.ClusterOCStyle != 1);
            for (int idx = firstVis; idx <= lastVis; ++idx)
            {
                const int cx = sc.BarIndexToXPixelCoordinate(idx);
                const int leftMidX = (idx > 0) ? ((sc.BarIndexToXPixelCoordinate(idx - 1) + cx) / 2) : (cx - halfSpace);
                const int xO = leftMidX + splitOff, yO = sc.RegionValueToYPixelCoordinate((float)sc.Open[idx], sc.GraphRegion);
                if (xO - dotR >= rLeft && xO + dotR <= rRight && yO - dotR >= rTop && yO + dotR <= rBot)
                    DrawDot(sc, xO, yO, dotR, cfg.ClusterOCCol, hollowOpen, cfg.ChartBg);
            }
            for (int idx = firstVis; idx <= lastVis; ++idx)
            {
                const int cx = sc.BarIndexToXPixelCoordinate(idx);
                const int rightMidX = (idx + 1 < sc.ArraySize) ? ((cx + sc.BarIndexToXPixelCoordinate(idx + 1)) / 2) : (cx + halfSpace);
                const int xC = rightMidX - splitOff, yC = sc.RegionValueToYPixelCoordinate((float)sc.Close[idx], sc.GraphRegion);
                if (xC - dotR >= rLeft && xC + dotR <= rRight && yC - dotR >= rTop && yC + dotR <= rBot)
                    DrawDot(sc, xC, yC, dotR, cfg.ClusterOCCol, false, cfg.ChartBg);
            }
        }
    }

    void DrawPriceTrace(SCStudyInterfaceRef sc, const RenderConfig& cfg,
                        int firstVis, int lastVis, int rLeft, int rRight, int rTop, int rBot)
    {
        if (firstVis > lastVis) return;
        const int regW = rRight - rLeft + 1;
        if (regW <= 2 || regW > 8192) return;
        struct PC { bool set = false; float cl = 0.0f; };
        std::vector<PC> cols((size_t)regW);
        for (int idx = firstVis; idx <= lastVis; ++idx)
        {
            const int cx = sc.BarIndexToXPixelCoordinate(idx);
            if (cx >= rLeft && cx <= rRight) cols[(size_t)(cx - rLeft)] = { true, (float)sc.Close[idx] };
        }
        auto stroke = [&](uint32_t col, int w)
        {
            n_ACSIL::s_GraphicsPen p; p.m_PenColor.SetRGB(ColorR(col), ColorG(col), ColorB(col));
            p.m_PenStyle = n_ACSIL::s_GraphicsPen::e_PenStyle::PEN_STYLE_SOLID; p.m_Width = w; sc.Graphics.SetPen(p);
            bool havePrev = false; double px0 = 0.0, py0 = 0.0;
            for (int x = 0; x < regW; ++x)
            {
                if (!cols[(size_t)x].set) continue;
                const double cx = (double)(rLeft + x), cy = (double)sc.RegionValueToYPixelCoordinate(cols[(size_t)x].cl, sc.GraphRegion);
                if (havePrev)
                {
                    double sx0 = px0, sy0 = py0, sx1 = cx, sy1 = cy;
                    if (ClipLineToRect(sx0, sy0, sx1, sy1, (double)rLeft, (double)rTop, (double)rRight, (double)rBot))
                    { sc.Graphics.MoveTo((int)std::llround(sx0), (int)std::llround(sy0)); sc.Graphics.LineTo((int)std::llround(sx1), (int)std::llround(sy1)); }
                }
                px0 = cx; py0 = cy; havePrev = true;
            }
        };
        const int lw = std::max(1, std::min(4, cfg.PriceLineWidth));
        stroke(cfg.ChartBg, lw + 2);
        stroke(cfg.PriceLineColor, lw);
    }

    void RenderRightTags(SCStudyInterfaceRef sc, std::vector<RightTag>& tags,
                         const RenderConfig& cfg, double pxPerPt, int rLeft, int rRight, int rTop, int rBot)
    {
        if (tags.empty()) return;
        const int realH     = std::max(8, (int)std::ceil((double)cfg.FontSizePx * pxPerPt));
        const int realCharW = std::max(5, (int)std::ceil((double)realH * 0.62));
        const int stepY     = realH + 4;
        const int xTagRight = rRight - std::max(6, cfg.RightLabelShiftPx);
        const int bottomPad = cfg.ShowProfileBottomLabels ? (std::max(8, (int)std::ceil((double)cfg.ProfileLabelFontPx * pxPerPt)) + 8) : 4;
        const int minY = rTop + 2, maxY = std::max(minY, rBot - bottomPad - realH);

        std::sort(tags.begin(), tags.end(), [](const RightTag& a, const RightTag& b) { return a.yTarget < b.yTarget; });
        for (size_t i = 0; i < tags.size(); ++i)
        {
            tags[i].yDraw = std::max(minY, std::min(maxY, tags[i].yTarget - realH / 2));
            if (i > 0 && tags[i].yDraw < tags[i - 1].yDraw + stepY) tags[i].yDraw = tags[i - 1].yDraw + stepY;
        }
        if (tags.back().yDraw > maxY)
        {
            tags.back().yDraw = maxY;
            for (int i = (int)tags.size() - 2; i >= 0; --i)
                if (tags[(size_t)i].yDraw > tags[(size_t)(i + 1)].yDraw - stepY)
                    tags[(size_t)i].yDraw = std::max(minY, tags[(size_t)(i + 1)].yDraw - stepY);
        }

        SetSmallFont(sc, cfg.FontSizePx, false);
        for (const auto& t : tags)
        {
            const int estW = t.text.GetLength() * realCharW;
            DrawRect(sc, std::max(rLeft + 2, xTagRight - estW - 4), t.yDraw - 1, std::min(rRight - 2, xTagRight + 3), t.yDraw + realH + 1, cfg.ChartBg);
            DrawColoredTextAligned(sc, t.text, xTagRight, t.yDraw, t.col, TA_RIGHT);
        }
    }
}

void DrawAllInOneProfiles(HWND WindowHandle, HDC DeviceContext, SCStudyInterfaceRef sc)
{
    auto* pState = (AllInOneState*)sc.GetPersistentPointer(1);
    if (!pState || pState->Cfg.TickSize <= 0.0 || sc.ArraySize <= 0) return;

    const RenderConfig& cfg = pState->Cfg;
    const int rTop = sc.StudyRegionTopCoordinate, rBot = sc.StudyRegionBottomCoordinate;
    const int rLeft = sc.StudyRegionLeftCoordinate, rRight = sc.StudyRegionRightCoordinate;
    const int availW = rRight - rLeft;
    if (rBot <= rTop || availW <= 40) return;

    const double pxPerPt = GetPxPerPoint(DeviceContext);
    const int firstVis   = std::max(0, sc.IndexOfFirstVisibleBar);
    const int lastVis    = std::min(sc.ArraySize - 1, sc.IndexOfLastVisibleBar);
    const int barSpacing = GetEffectiveBarSpacing(sc, firstVis, lastVis);
    const int halfBarPx  = std::max(1, barSpacing / 2);

    // Exact visible Y-axis price bounds & pixels-per-tick
    const double pTop    = sc.YPixelCoordinateToGraphValue(rTop);
    const double pBot    = sc.YPixelCoordinateToGraphValue(rBot);
    const double visHiPx = std::max(pTop, pBot);
    const double visLoPx = std::min(pTop, pBot);
    const double visSpan = visHiPx - visLoPx;
    const double pxPerTick = (visSpan > 1e-9 && cfg.TickSize > 0.0)
        ? ((double)(rBot - rTop) * cfg.TickSize / visSpan)
        : 1.0;

    static const char* botLabels[P_COUNT]  = { "PY", "YR", "PC", "CTR", "PM", "MO", "PW", "WK", "PD", "DAY" };
    static const char* tagPrefixP[P_COUNT] = { "PY", "Y",  "PC", "C",   "PM", "M",  "PW", "W",  "PD", "D" };
    static const char* tagPrefixV[V_COUNT] = { "Y", "C", "M", "W", "D" };
    static const int   vwapToProf[V_COUNT] = { P_YEAR, P_CTR, P_MONTH, P_WEEK, P_DAY };

    auto isProfVisible = [&](int p) -> bool {
        if (!cfg.ShowProf[p]) return false;
        if (p == P_MONTH && cfg.HideCurrentMonthProfile) return false;
        return true;
    };

    std::vector<RightTag> rightTags;
    auto pushRightTag = [&](const char* prefix, const char* kind, double val, int yCenter, uint32_t col) {
        RightTag t; t.yTarget = yCenter; t.col = col;
        t.text.Format("%s %s %.*f", prefix, kind, cfg.PriceDecimals, val);
        rightTags.push_back(t);
    };

    // 1) Optional 17:00 Day Divider Lines
    if (cfg.ShowDividerLine)
    {
        const uint32_t divCol = BlendRGB(cfg.DayDividerColor, cfg.ChartBg, 0.45);
        for (const auto& dc : pState->DayCandles)
        {
            if (dc.StartBar < firstVis || dc.StartBar > lastVis) continue;
            const int divX = sc.BarIndexToXPixelCoordinate(dc.StartBar) - halfBarPx;
            if (divX >= rLeft && divX <= rRight) DrawMatchedVLine(sc, divX, rTop, rBot, 1, LINESTYLE_DASH, divCol);
        }
    }

    // 2) Right-Facing Profiles (All Right Macro->Micro, All Right Micro->Macro, or Split Left & Right)
    int visProfCount = 0;
    for (int p = 0; p < P_COUNT; ++p) if (isProfVisible(p)) ++visProfCount;
    const int usableW      = std::max(120, availW - cfg.RightMarginPx);
    const int maxSafeProfW = std::max(20, usableW / std::max(6, visProfCount + 2));
    const int profW        = std::max(20, std::min(cfg.ProfWidthPx, maxSafeProfW));
    const int gapPx        = std::max(2, cfg.ProfGapPx);
    const int grpGap       = std::max(gapPx, cfg.GroupGapPx);
    const double curA      = cfg.CurrProfOpacity / 100.0;
    const double prvA      = cfg.PrevProfOpacity / 100.0;

    auto measureProfileRange = [&](const int* order, int count) -> int
    {
        int totalW = 0, prevGroup = -1;
        for (int i = 0; i < count; ++i)
        {
            const int p = order[i];
            if (!isProfVisible(p)) continue;
            const int grp = p / 2;
            if (prevGroup >= 0) totalW += (grp != prevGroup) ? grpGap : gapPx;
            totalW += profW;
            prevGroup = grp;
        }
        return totalW;
    };

    auto drawProfileRange = [&](const int* order, int count, int startX)
    {
        int curX = startX, prevGroup = -1;
        for (int i = 0; i < count; ++i)
        {
            const int p = order[i];
            if (!isProfVisible(p)) continue;
            const int grp = p / 2;
            if (prevGroup >= 0) curX += (grp != prevGroup) ? grpGap : gapPx;
            const bool isCurr = ((p % 2) == 1);
            const bool showVwapOnProf = isCurr && (cfg.ShowVwap[p / 2] != 0);
            DrawRightFacingProfile(sc, pState->Prof[p], pState->Lvl[p], curX, profW,
                                   cfg.DeltaColorMode, cfg.ProfScaleMode,
                                   isCurr ? curA : prvA, cfg.ChartBg, cfg.Pals[p], cfg.TickSize,
                                   visHiPx, visLoPx, pxPerTick,
                                   cfg.LevelMode[p] != 3, showVwapOnProf,
                                   cfg.ShowProfileBottomLabels ? botLabels[p] : "", cfg.ProfileLabelFontPx, pxPerPt,
                                   rLeft, rRight, rTop, rBot);
            curX += profW;
            prevGroup = grp;
        }
    };

    if (cfg.ProfileLayout == 0)
    {
        static const int macroToMicro[P_COUNT] = {
            P_PREV_YEAR, P_YEAR, P_PREV_CTR, P_CTR, P_PREV_MONTH, P_MONTH, P_PREV_WEEK, P_WEEK, P_PREV_DAY, P_DAY
        };
        const int totalW = measureProfileRange(macroToMicro, P_COUNT);
        drawProfileRange(macroToMicro, P_COUNT, rRight - cfg.RightMarginPx - totalW);
    }
    else if (cfg.ProfileLayout == 1)
    {
        static const int microToMacro[P_COUNT] = {
            P_DAY, P_PREV_DAY, P_WEEK, P_PREV_WEEK, P_MONTH, P_PREV_MONTH, P_CTR, P_PREV_CTR, P_YEAR, P_PREV_YEAR
        };
        const int totalW = measureProfileRange(microToMacro, P_COUNT);
        drawProfileRange(microToMacro, P_COUNT, rRight - cfg.RightMarginPx - totalW);
    }
    else
    {
        static const int leftProfs[6]  = { P_PREV_YEAR, P_YEAR, P_PREV_CTR, P_CTR, P_PREV_MONTH, P_MONTH };
        static const int rightProfs[4] = { P_PREV_WEEK, P_WEEK, P_PREV_DAY, P_DAY };
        drawProfileRange(leftProfs, 6, rLeft + cfg.LeftMarginPx);
        const int totalRightW = measureProfileRange(rightProfs, 4);
        drawProfileRange(rightProfs, 4, rRight - cfg.RightMarginPx - totalRightW);
    }

    // 3) Extended (Mode 1) or Developing (Mode 2) POC (2px Dashed) / VAH / VAL (1px Dashed) in Matching Timeframe Color
    const int lastIdx   = sc.ArraySize - 1;
    const int xExtStart = std::max(rLeft, sc.BarIndexToXPixelCoordinate(lastIdx));
    const int xExtEnd   = rRight - 2;

    for (int p = 0; p < P_COUNT; ++p)
    {
        if (p == P_MONTH && cfg.HideCurrentMonthProfile) continue;
        const int mode = cfg.LevelMode[p];
        if (mode == 1 && pState->Lvl[p].HasLevels)
        {
            const int yVah = sc.RegionValueToYPixelCoordinate((float)pState->Lvl[p].Vah, sc.GraphRegion);
            const int yPoc = sc.RegionValueToYPixelCoordinate((float)pState->Lvl[p].Poc, sc.GraphRegion);
            const int yVal = sc.RegionValueToYPixelCoordinate((float)pState->Lvl[p].Val, sc.GraphRegion);
            if (yVah >= rTop && yVah <= rBot) { DrawMatchedHLine(sc, rLeft, xExtEnd, yVah, 1, LINESTYLE_DASH, cfg.Pals[p].VaCol);  if (cfg.ShowRightLabels) pushRightTag(tagPrefixP[p], "VAH", pState->Lvl[p].Vah, yVah, cfg.Pals[p].VaCol); }
            if (yPoc >= rTop && yPoc <= rBot) { DrawMatchedHLine(sc, rLeft, xExtEnd, yPoc, 2, LINESTYLE_DASH, cfg.Pals[p].PocCol); if (cfg.ShowRightLabels) pushRightTag(tagPrefixP[p], "POC", pState->Lvl[p].Poc, yPoc, cfg.Pals[p].PocCol); }
            if (yVal >= rTop && yVal <= rBot) { DrawMatchedHLine(sc, rLeft, xExtEnd, yVal, 1, LINESTYLE_DASH, cfg.Pals[p].VaCol);  if (cfg.ShowRightLabels) pushRightTag(tagPrefixP[p], "VAL", pState->Lvl[p].Val, yVal, cfg.Pals[p].VaCol); }
        }
        else if (mode == 2)
        {
            DrawDevelopingLevels(sc, pState->DevSeries[p], cfg.Pals[p], firstVis, lastVis, halfBarPx, rLeft, rRight, rTop, rBot);
            if ((p % 2) == 1 && pState->Lvl[p].HasLevels && xExtEnd > xExtStart)
            {
                const int yVah = sc.RegionValueToYPixelCoordinate((float)pState->Lvl[p].Vah, sc.GraphRegion);
                const int yPoc = sc.RegionValueToYPixelCoordinate((float)pState->Lvl[p].Poc, sc.GraphRegion);
                const int yVal = sc.RegionValueToYPixelCoordinate((float)pState->Lvl[p].Val, sc.GraphRegion);
                if (yVah >= rTop && yVah <= rBot) { DrawMatchedHLine(sc, xExtStart, xExtEnd, yVah, 1, LINESTYLE_DASH, cfg.Pals[p].VaCol);  if (cfg.ShowRightLabels) pushRightTag(tagPrefixP[p], "VAH", pState->Lvl[p].Vah, yVah, cfg.Pals[p].VaCol); }
                if (yPoc >= rTop && yPoc <= rBot) { DrawMatchedHLine(sc, xExtStart, xExtEnd, yPoc, 2, LINESTYLE_DASH, cfg.Pals[p].PocCol); if (cfg.ShowRightLabels) pushRightTag(tagPrefixP[p], "POC", pState->Lvl[p].Poc, yPoc, cfg.Pals[p].PocCol); }
                if (yVal >= rTop && yVal <= rBot) { DrawMatchedHLine(sc, xExtStart, xExtEnd, yVal, 1, LINESTYLE_DASH, cfg.Pals[p].VaCol);  if (cfg.ShowRightLabels) pushRightTag(tagPrefixP[p], "VAL", pState->Lvl[p].Val, yVal, cfg.Pals[p].VaCol); }
            }
        }
    }

    // 4) HTF Candle Outlines (Monthly -> Weekly -> Daily) behind clusters
    if (cfg.ShowMonthCandles)
        DrawHtfCandleOutlines(sc, pState->MonthCandles, cfg.HtfColorMode, cfg.Pals[P_MONTH].VwapCol, cfg.HtfBullColor, cfg.HtfBearColor,
                              cfg.MonthCandleOpacity / 100.0, 2, IndexToStyle(cfg.MonthCandleStyle), 3,
                              cfg.ChartBg, firstVis, lastVis, halfBarPx, rLeft, rRight, rTop, rBot);
    if (cfg.ShowWeekCandles)
        DrawHtfCandleOutlines(sc, pState->WeekCandles, cfg.HtfColorMode, cfg.Pals[P_WEEK].VwapCol, cfg.HtfBullColor, cfg.HtfBearColor,
                              cfg.WeekCandleOpacity / 100.0, 2, IndexToStyle(cfg.WeekCandleStyle), 2,
                              cfg.ChartBg, firstVis, lastVis, halfBarPx, rLeft, rRight, rTop, rBot);
    if (cfg.ShowDayCandles)
        DrawHtfCandleOutlines(sc, pState->DayCandles, cfg.HtfColorMode, cfg.Pals[P_DAY].VwapCol, cfg.HtfBullColor, cfg.HtfBearColor,
                              cfg.DayCandleOpacity / 100.0, 1, LINESTYLE_SOLID, 1,
                              cfg.ChartBg, firstVis, lastVis, halfBarPx, rLeft, rRight, rTop, rBot);

    // 5) Exact Persistent VWAPs (2px Solid) + SD Bands (1px Solid Muted)
    // Drawn lower TF -> higher TF (Day -> Week -> Month -> Contract -> Year) so higher TF always renders on top
    for (int v = V_COUNT - 1; v >= 0; --v)
    {
        if (!cfg.ShowSD[v]) continue;
        DrawVwapAndBands(sc, pState->VwapSeries[v], pState->VwapSub[v],
                         false, true,
                         tagPrefixV[v], cfg.Pals[vwapToProf[v]], cfg,
                         firstVis, lastVis, halfBarPx, rLeft, rRight, rTop, rBot, rightTags);
    }
    for (int v = V_COUNT - 1; v >= 0; --v)
    {
        if (!cfg.ShowVwap[v]) continue;
        DrawVwapAndBands(sc, pState->VwapSeries[v], pState->VwapSub[v],
                         true, false,
                         tagPrefixV[v], cfg.Pals[vwapToProf[v]], cfg,
                         firstVis, lastVis, halfBarPx, rLeft, rRight, rTop, rBot, rightTags);
    }

    // 6) Daily Settlement (Deeper Pink, 2px Solid) + Solid Thin 30s High/Low Range (58% Opacity)
    if (cfg.ShowSettlement)
    {
        const SubgraphLineStyles settStyle  = IndexToStyle(cfg.SettLineStyle);
        const SubgraphLineStyles rangeStyle = IndexToStyle(cfg.SettRangeStyle);
        const uint32_t rangeCol = (cfg.SettRangeOpacity >= 100) ? cfg.SettRangeColor : BlendRGB(cfg.SettRangeColor, cfg.ChartBg, cfg.SettRangeOpacity / 100.0);

        if (!pState->Settlements.empty())
        {
            for (size_t s = 0; s < pState->Settlements.size(); ++s)
            {
                const SettlementRecord& rec = pState->Settlements[s];
                const bool isLast = (s + 1 == pState->Settlements.size());
                const int startBar = rec.StartBar;
                const int endBar   = isLast ? (sc.ArraySize - 1) : (pState->Settlements[s + 1].StartBar - 1);
                if (startBar < 0 || startBar >= sc.ArraySize || (!isLast && (endBar < firstVis || startBar > lastVis))) continue;
                const int nextStartBar = isLast ? sc.ArraySize : pState->Settlements[s + 1].StartBar;
                const int xL = (startBar < firstVis) ? rLeft : std::max(rLeft, sc.BarIndexToXPixelCoordinate(startBar) - halfBarPx);
                const int xR = (isLast || nextStartBar > lastVis) ? xExtEnd : std::min(xExtEnd, sc.BarIndexToXPixelCoordinate(nextStartBar) - halfBarPx);
                if (xR <= xL) continue;

                double settPx = rec.SettPrice;
                if (isLast && cfg.UseExchangeSett && pState->ExchangeSettPrice > 0.0
                    && (pState->LastRefDT >= rec.NextSessionOpen || rec.IsEarlyClose))
                {
                    const double tol = 4.0 * cfg.TickSize;
                    if (!rec.HasRange || (pState->ExchangeSettPrice >= rec.Low - tol && pState->ExchangeSettPrice <= rec.High + tol))
                        settPx = pState->ExchangeSettPrice;
                }
                if (cfg.ShowSettRange && rec.HasRange)
                {
                    const int yHi = sc.RegionValueToYPixelCoordinate((float)rec.High, sc.GraphRegion);
                    const int yLo = sc.RegionValueToYPixelCoordinate((float)rec.Low,  sc.GraphRegion);
                    if (yHi >= rTop && yHi <= rBot) DrawMatchedHLine(sc, xL, xR, yHi, 1, rangeStyle, rangeCol);
                    if (yLo >= rTop && yLo <= rBot) DrawMatchedHLine(sc, xL, xR, yLo, 1, rangeStyle, rangeCol);
                }
                if (settPx > 0.0)
                {
                    const int ySett = sc.RegionValueToYPixelCoordinate((float)settPx, sc.GraphRegion);
                    if (ySett >= rTop && ySett <= rBot)
                    {
                        DrawMatchedHLine(sc, xL, xR, ySett, cfg.SettLineWidth, settStyle, cfg.SettColor);
                        if (isLast && cfg.ShowRightLabels) { RightTag t; t.yTarget = ySett; t.col = cfg.SettColor; t.text.Format("SETT %.*f", cfg.PriceDecimals, settPx); rightTags.push_back(t); }
                    }
                }
            }
        }
        else if (cfg.UseExchangeSett && pState->ExchangeSettPrice > 0.0)
        {
            const int ySett = sc.RegionValueToYPixelCoordinate((float)pState->ExchangeSettPrice, sc.GraphRegion);
            if (ySett >= rTop && ySett <= rBot)
            {
                DrawMatchedHLine(sc, rLeft, xExtEnd, ySett, cfg.SettLineWidth, settStyle, cfg.SettColor);
                if (cfg.ShowRightLabels) { RightTag t; t.yTarget = ySett; t.col = cfg.SettColor; t.text.Format("SETT %.*f", cfg.PriceDecimals, pState->ExchangeSettPrice); rightTags.push_back(t); }
            }
        }
    }

    // 7) Current Price Line (Gold)
    if (cfg.ShowCurrPriceLine && xExtEnd > xExtStart)
    {
        const int yLast = sc.RegionValueToYPixelCoordinate((float)sc.Close[lastIdx], sc.GraphRegion);
        if (yLast >= rTop && yLast <= rBot)
            DrawMatchedHLine(sc, xExtStart, xExtEnd, yLast, 1, IndexToStyle(cfg.CurrPriceStyle), cfg.CurrPriceColor);
    }

    // 8) Price Overlay (Auto: Candles when bar spacing <= 45, 1-Tick Clusters when > 45)
    if (cfg.PriceDisplayMode == 0)
    {
        if (barSpacing > cfg.ClusterMinSpacingPx)
            DrawClusterBars(sc, pState, cfg, pxPerPt, pxPerTick, barSpacing, firstVis, lastVis, rLeft, rRight, rTop, rBot);
        else
            DrawCandles(sc, cfg, barSpacing, firstVis, lastVis, rLeft, rRight, rTop, rBot);
    }
    else if (cfg.PriceDisplayMode == 1) DrawCandles(sc, cfg, barSpacing, firstVis, lastVis, rLeft, rRight, rTop, rBot);
    else if (cfg.PriceDisplayMode == 2) DrawClusterBars(sc, pState, cfg, pxPerPt, pxPerTick, barSpacing, firstVis, lastVis, rLeft, rRight, rTop, rBot);
    else if (cfg.PriceDisplayMode == 3) DrawPriceTrace(sc, cfg, firstVis, lastVis, rLeft, rRight, rTop, rBot);

    // 9) De-Overlapped Right-Edge Labels on Top
    if (cfg.ShowRightLabels) RenderRightTags(sc, rightTags, cfg, pxPerPt, rLeft, rRight, rTop, rBot);

    sc.Graphics.ResetTextFont(); sc.Graphics.ResetTextColor(); sc.Graphics.ResetTextAlign();
    sc.Graphics.ResetBackgroundMode(); sc.Graphics.ResetBrush(); sc.Graphics.ResetPen();
}

SCSFExport scsf_AllInOneProfiles(SCStudyInterfaceRef sc)
{
    // Subgraphs tab = Unified Color Pickers for every visual element (DRAWSTYLE_IGNORE)
    SCSubgraphRef Sg_PrevProf    = sc.Subgraph[0];
    SCSubgraphRef Sg_PrevLevels  = sc.Subgraph[1];
    SCSubgraphRef Sg_YearProf    = sc.Subgraph[2];
    SCSubgraphRef Sg_YearLevels  = sc.Subgraph[3];
    SCSubgraphRef Sg_CtrProf     = sc.Subgraph[4];
    SCSubgraphRef Sg_CtrLevels   = sc.Subgraph[5];
    SCSubgraphRef Sg_MonthProf   = sc.Subgraph[6];
    SCSubgraphRef Sg_MonthLevels = sc.Subgraph[7];
    SCSubgraphRef Sg_WeekProf    = sc.Subgraph[8];
    SCSubgraphRef Sg_WeekLevels  = sc.Subgraph[9];
    SCSubgraphRef Sg_DayProf     = sc.Subgraph[10];
    SCSubgraphRef Sg_DayLevels   = sc.Subgraph[11];
    SCSubgraphRef Sg_HtfCandles  = sc.Subgraph[12];
    SCSubgraphRef Sg_Clusters    = sc.Subgraph[13];
    SCSubgraphRef Sg_ClusterMisc = sc.Subgraph[14];
    SCSubgraphRef Sg_PriceLine   = sc.Subgraph[15];
    SCSubgraphRef Sg_Settlement  = sc.Subgraph[16];
    SCSubgraphRef Sg_PriceMisc   = sc.Subgraph[17];

    // [1. GENERAL]
    SCInputRef In_OpenHour            = sc.Input[0];
    SCInputRef In_OpenMinute          = sc.Input[1];
    SCInputRef In_ValueAreaPct        = sc.Input[2];
    SCInputRef In_ContractStartMode   = sc.Input[3];
    SCInputRef In_DeltaColorMode      = sc.Input[4];
    SCInputRef In_ProfileLayout       = sc.Input[5];
    SCInputRef In_ProfScaleMode       = sc.Input[6];
    SCInputRef In_ProfWidthPx         = sc.Input[7];
    SCInputRef In_ProfGapPx           = sc.Input[8];
    SCInputRef In_GroupGapPx          = sc.Input[9];
    SCInputRef In_LeftMarginPx        = sc.Input[10];
    SCInputRef In_RightMarginPx       = sc.Input[11];
    SCInputRef In_CurrProfOpacity     = sc.Input[12];
    SCInputRef In_PrevProfOpacity     = sc.Input[13];

    // [2. YEAR (White)]
    SCInputRef In_ShowPrevYear        = sc.Input[14];
    SCInputRef In_PrevYearLvlMode     = sc.Input[15];
    SCInputRef In_ShowYear            = sc.Input[16];
    SCInputRef In_YearLvlMode         = sc.Input[17];
    SCInputRef In_ShowYearVwap        = sc.Input[18];
    SCInputRef In_ShowYearSD          = sc.Input[19];

    // [3. CONTRACT (Gold)]
    SCInputRef In_ShowPrevCtr         = sc.Input[20];
    SCInputRef In_PrevCtrLvlMode      = sc.Input[21];
    SCInputRef In_ShowCtr             = sc.Input[22];
    SCInputRef In_CtrLvlMode          = sc.Input[23];
    SCInputRef In_ShowCtrVwap         = sc.Input[24];
    SCInputRef In_ShowCtrSD           = sc.Input[25];

    // [4. MONTH (Cyan)]
    SCInputRef In_ShowPrevMonth       = sc.Input[26];
    SCInputRef In_PrevMonthLvlMode    = sc.Input[27];
    SCInputRef In_ShowMonth           = sc.Input[28];
    SCInputRef In_MonthLvlMode        = sc.Input[29];
    SCInputRef In_ShowMonthVwap       = sc.Input[30];
    SCInputRef In_ShowMonthSD         = sc.Input[31];
    SCInputRef In_HideRollMonthMode   = sc.Input[32];

    // [5. WEEK (Orange)]
    SCInputRef In_ShowPrevWeek        = sc.Input[33];
    SCInputRef In_PrevWeekLvlMode     = sc.Input[34];
    SCInputRef In_ShowWeek            = sc.Input[35];
    SCInputRef In_WeekLvlMode         = sc.Input[36];
    SCInputRef In_ShowWeekVwap        = sc.Input[37];
    SCInputRef In_ShowWeekSD          = sc.Input[38];

    // [6. DAY (Purple)]
    SCInputRef In_ShowPrevDay         = sc.Input[39];
    SCInputRef In_PrevDayLvlMode      = sc.Input[40];
    SCInputRef In_ShowDay             = sc.Input[41];
    SCInputRef In_DayLvlMode          = sc.Input[42];
    SCInputRef In_ShowDayVwap         = sc.Input[43];
    SCInputRef In_ShowDaySD           = sc.Input[44];
    SCInputRef In_ShowDividerLine     = sc.Input[45];

    // [7. VWAP & SD STYLE]
    SCInputRef In_KeepHistVwaps       = sc.Input[46];
    SCInputRef In_MacroSDCount        = sc.Input[47];
    SCInputRef In_MacroSDOpacity      = sc.Input[48];
    SCInputRef In_MacroSDStyle        = sc.Input[49];
    SCInputRef In_ShowMacroSDLabels   = sc.Input[50];
    SCInputRef In_SubBarVwapMode      = sc.Input[51];
    SCInputRef In_SmoothVwapSlices    = sc.Input[52];

    // [8. HTF CANDLE OUTLINES]
    SCInputRef In_ShowDayCandles      = sc.Input[53];
    SCInputRef In_ShowWeekCandles     = sc.Input[54];
    SCInputRef In_ShowMonthCandles    = sc.Input[55];
    SCInputRef In_HtfColorMode        = sc.Input[56];
    SCInputRef In_DayCandleOpacity    = sc.Input[57];
    SCInputRef In_WeekCandleOpacity   = sc.Input[58];
    SCInputRef In_MonthCandleOpacity  = sc.Input[59];
    SCInputRef In_WeekCandleStyle     = sc.Input[60];
    SCInputRef In_MonthCandleStyle    = sc.Input[61];

    // [9. CLUSTERS & DELTA]
    SCInputRef In_PriceDisplayMode    = sc.Input[62];
    SCInputRef In_ClusterMinSpacingPx = sc.Input[63];
    SCInputRef In_ClusterScaleMode    = sc.Input[64];
    SCInputRef In_ClusterVolColor     = sc.Input[65];
    SCInputRef In_ClusterWidthPct     = sc.Input[66];
    SCInputRef In_ClusterOCStyle      = sc.Input[67];
    SCInputRef In_ClusterOCRadius     = sc.Input[68];
    SCInputRef In_ShowBarNetDelta     = sc.Input[69];
    SCInputRef In_ShowBarMinMaxDelta  = sc.Input[70];
    SCInputRef In_DeltaMinSpacingPx   = sc.Input[71];
    SCInputRef In_DeltaLookbackBars   = sc.Input[72];
    SCInputRef In_ClusterFontPx       = sc.Input[73];
    SCInputRef In_DeltaTopOffsetPx    = sc.Input[74];
    SCInputRef In_DeltaRowGapPx       = sc.Input[75];
    SCInputRef In_DeltaHorizGapPx     = sc.Input[76];

    // [10. SETTLEMENT & LABELS]
    SCInputRef In_ShowSettlement      = sc.Input[77];
    SCInputRef In_UseExchangeSett     = sc.Input[78];
    SCInputRef In_SettLineStyle       = sc.Input[79];
    SCInputRef In_SettLineWidth       = sc.Input[80];
    SCInputRef In_ShowSettRange       = sc.Input[81];
    SCInputRef In_SettRangeOpacity    = sc.Input[82];
    SCInputRef In_SettRangeStyle      = sc.Input[83];
    SCInputRef In_ShowCurrPriceLine   = sc.Input[84];
    SCInputRef In_CurrPriceStyle      = sc.Input[85];
    SCInputRef In_ShowRightLabels     = sc.Input[86];
    SCInputRef In_RightLabelShiftPx   = sc.Input[87];
    SCInputRef In_FontSizePx          = sc.Input[88];
    SCInputRef In_ShowBottomLabels    = sc.Input[89];
    SCInputRef In_ProfileLabelFontPx  = sc.Input[90];

    if (sc.SetDefaults)
    {
        sc.GraphName                         = "AllInOneProfiles";
        sc.StudyDescription                  = "FREE community study for r/SierraChart (PolyForm Noncommercial 1.0.0 — not for sale). Unified 10-profile layout defaulting to true 1-tick profiles & 1-tick clusters (auto-switching to candles at bar spacing <= 45), full color customization on the Subgraphs tab, dashed POC/VA levels matching profile colors, solid persistent historical multi-TF VWAPs & thin solid SD bands with roll-month filter, HTF candle outlines, all-days back-adjusted Daily Settlement & true 1-tick H/L Delta across prior continuous-contract .scid files, full 1-tick data up through 1-Day charts, and freeze-safe tick-exact support on > 1-Day (e.g. 7-Day) Intraday (.scid) charts.";
        sc.AutoLoop                          = 0;
        sc.GraphRegion                       = 0;
        sc.ScaleRangeType                    = SCALE_SAMEASREGION;
        sc.DrawStudyUnderneathMainPriceGraph = 1;
        sc.MaintainVolumeAtPriceData         = 1;
        sc.MaintainAdditionalChartDataArrays = 1;
        sc.UsesMarketDepthData               = 0;
        sc.MaintainHistoricalMarketDepthData = 0;
        sc.CalculationPrecedence             = LOW_PREC_LEVEL;

        auto initColor1 = [](SCSubgraphRef& sg, const char* name, uint32_t c1) {
            sg.Name = name; sg.DrawStyle = DRAWSTYLE_IGNORE; sg.DrawZeros = 0;
            sg.DisplayNameValueInWindowsFlags = 0; sg.DisplayNameValueInDataLine = 0;
            sg.PrimaryColor = c1; sg.SecondaryColorUsed = 0;
        };
        auto initColor2 = [](SCSubgraphRef& sg, const char* name, uint32_t c1, uint32_t c2) {
            sg.Name = name; sg.DrawStyle = DRAWSTYLE_IGNORE; sg.DrawZeros = 0;
            sg.DisplayNameValueInWindowsFlags = 0; sg.DisplayNameValueInDataLine = 0;
            sg.PrimaryColor = c1; sg.SecondaryColor = c2; sg.SecondaryColorUsed = 1;
        };

        // Unified Subgraphs Tab Color Pickers
        initColor2(Sg_PrevProf,    "[PROFILE] Previous (Buy / Sell)",          RGB(140, 146, 156), RGB(68,  73,  82));
        initColor1(Sg_PrevLevels,  "[LEVELS] Previous (POC / VA / Edge)",      RGB(165, 172, 182));
        initColor2(Sg_YearProf,    "[PROFILE] Year White (Buy / Sell)",        RGB(242, 245, 250), RGB(165, 172, 184));
        initColor1(Sg_YearLevels,  "[LEVELS] Year White (VWAP / POC / VA)",    RGB(248, 248, 248));
        initColor2(Sg_CtrProf,     "[PROFILE] Contract Yellow (Buy / Sell)",   RGB(242, 218, 44),  RGB(168, 144, 18));
        initColor1(Sg_CtrLevels,   "[LEVELS] Contract Yellow (VWAP / POC / VA)", RGB(248, 224, 58));
        initColor2(Sg_MonthProf,   "[PROFILE] Month Blue (Buy / Sell)",        RGB(46,  108, 220), RGB(22,  54,  138));
        initColor1(Sg_MonthLevels, "[LEVELS] Month Blue (VWAP / POC / VA)",    RGB(72,  132, 240));
        initColor2(Sg_WeekProf,    "[PROFILE] Week Orange (Buy / Sell)",       RGB(224, 114, 24),  RGB(152, 64,  12));
        initColor1(Sg_WeekLevels,  "[LEVELS] Week Orange (VWAP / POC / VA)",   RGB(232, 124, 34));
        initColor2(Sg_DayProf,     "[PROFILE] Day Purple (Buy / Sell)",        RGB(108, 46,  178), RGB(58,  18,  108));
        initColor1(Sg_DayLevels,   "[LEVELS] Day Purple (VWAP / POC / VA)",    RGB(128, 66,  196));
        initColor2(Sg_HtfCandles,  "[HTF CANDLES] Outlines (Bull / Bear)",     RGB(45,  255, 130), RGB(255, 92,  92));
        initColor2(Sg_Clusters,    "[CLUSTERS] Bars & Candles (Buy / Sell)",   RGB(18,  175, 78),  RGB(202, 46,  46));
        initColor2(Sg_ClusterMisc, "[CLUSTERS] Spine / Open-Close Dots",       RGB(135, 140, 150), RGB(255, 255, 255));
        initColor1(Sg_PriceLine,   "[CLUSTERS] Gold Close Line",               RGB(224, 174, 34));
        Sg_PriceLine.LineWidth = 2;
        initColor2(Sg_Settlement,  "[SETTLEMENT] Sett Line / 30s Range",       RGB(185, 45,  168), RGB(185, 45,  168));
        initColor2(Sg_PriceMisc,   "[PRICE] Current Price / Day Divider",      RGB(224, 182, 36),  RGB(115, 120, 138));

        const char* lvlOpts = "Profile Only (Default);Extend Full Chart (Static);Developing (Across Period);Off";

        // [1. GENERAL]
        In_OpenHour.Name          = "[1. GENERAL] Session Open Hour (Chart TZ, 0-23)"; In_OpenHour.SetInt(17); In_OpenHour.SetIntLimits(0, 23);
        In_OpenMinute.Name        = "[1. GENERAL] Session Open Minute (0-59)";         In_OpenMinute.SetInt(0); In_OpenMinute.SetIntLimits(0, 59);
        In_ValueAreaPct.Name      = "[1. GENERAL] Value Area Percentage (%)";          In_ValueAreaPct.SetInt(70); In_ValueAreaPct.SetIntLimits(1, 99);
        In_ContractStartMode.Name = "[1. GENERAL] Contract Roll Start Anchor";
        In_ContractStartMode.SetCustomInputStrings("Auto CME Roll (Sun 17:00 CT);Auto Early Roll (Wed 17:00 CT);Auto Prev Expiration (Fri 17:00 CT);All Loaded Bars");
        In_ContractStartMode.SetCustomInputIndex(0);
        In_DeltaColorMode.Name    = "[1. GENERAL] Profile Coloring Mode";
        In_DeltaColorMode.SetCustomInputStrings("Solid Row by Net Delta;Split Buy/Sell Horizontally");
        In_DeltaColorMode.SetCustomInputIndex(0);
        In_ProfileLayout.Name     = "[1. GENERAL] Profile Layout";
        In_ProfileLayout.SetCustomInputStrings("All Right (Macro -> Micro);All Right (Micro -> Macro);Split Left & Right");
        In_ProfileLayout.SetCustomInputIndex(0);
        In_ProfScaleMode.Name     = "[1. GENERAL] Profile Width Scaling";
        In_ProfScaleMode.SetCustomInputStrings("Full Profile Max (Stable Width);Visible Range Max (Zoom Magnify)");
        In_ProfScaleMode.SetCustomInputIndex(0);
        In_ProfWidthPx.Name       = "[1. GENERAL] Each Profile Max Width (Px)";        In_ProfWidthPx.SetInt(60); In_ProfWidthPx.SetIntLimits(20, 250);
        In_ProfGapPx.Name         = "[1. GENERAL] Gap Between Prev & Curr (Px)";       In_ProfGapPx.SetInt(6); In_ProfGapPx.SetIntLimits(2, 60);
        In_GroupGapPx.Name        = "[1. GENERAL] Gap Between Timeframe Groups (Px)";  In_GroupGapPx.SetInt(12); In_GroupGapPx.SetIntLimits(2, 80);
        In_LeftMarginPx.Name      = "[1. GENERAL] Left Profiles Edge Margin (Px)";     In_LeftMarginPx.SetInt(10); In_LeftMarginPx.SetIntLimits(0, 300);
        In_RightMarginPx.Name     = "[1. GENERAL] Right Profiles Edge Margin (Px)";    In_RightMarginPx.SetInt(150); In_RightMarginPx.SetIntLimits(0, 500);
        In_CurrProfOpacity.Name   = "[1. GENERAL] Current Profiles Opacity (%)";       In_CurrProfOpacity.SetInt(60); In_CurrProfOpacity.SetIntLimits(10, 100);
        In_PrevProfOpacity.Name   = "[1. GENERAL] Previous Profiles Opacity (%)";      In_PrevProfOpacity.SetInt(46); In_PrevProfOpacity.SetIntLimits(10, 100);

        // [2. YEAR (White)]
        In_ShowPrevYear.Name      = "[2. YEAR] Show Prev Year Profile (Grey)";         In_ShowPrevYear.SetYesNo(1);
        In_PrevYearLvlMode.Name   = "[2. YEAR] Prev Year POC/VA Lines";                In_PrevYearLvlMode.SetCustomInputStrings(lvlOpts); In_PrevYearLvlMode.SetCustomInputIndex(0);
        In_ShowYear.Name          = "[2. YEAR] Show Yearly Profile (White)";           In_ShowYear.SetYesNo(1);
        In_YearLvlMode.Name       = "[2. YEAR] Yearly POC/VA Lines";                   In_YearLvlMode.SetCustomInputStrings(lvlOpts); In_YearLvlMode.SetCustomInputIndex(0);
        In_ShowYearVwap.Name      = "[2. YEAR] Show Yearly VWAP (Solid)";              In_ShowYearVwap.SetYesNo(1);
        In_ShowYearSD.Name        = "[2. YEAR] Show Yearly SD Bands";                  In_ShowYearSD.SetYesNo(1);

        // [3. CONTRACT (Gold)]
        In_ShowPrevCtr.Name       = "[3. CONTRACT] Show Prev Contract Profile (Grey)"; In_ShowPrevCtr.SetYesNo(0);
        In_PrevCtrLvlMode.Name    = "[3. CONTRACT] Prev Contract POC/VA Lines";        In_PrevCtrLvlMode.SetCustomInputStrings(lvlOpts); In_PrevCtrLvlMode.SetCustomInputIndex(0);
        In_ShowCtr.Name           = "[3. CONTRACT] Show Contract Profile (Yellow)";      In_ShowCtr.SetYesNo(1);
        In_CtrLvlMode.Name        = "[3. CONTRACT] Contract POC/VA Lines";             In_CtrLvlMode.SetCustomInputStrings(lvlOpts); In_CtrLvlMode.SetCustomInputIndex(0);
        In_ShowCtrVwap.Name       = "[3. CONTRACT] Show Contract VWAP (Solid)";        In_ShowCtrVwap.SetYesNo(1);
        In_ShowCtrSD.Name         = "[3. CONTRACT] Show Contract SD Bands";            In_ShowCtrSD.SetYesNo(1);

        // [4. MONTH (Cyan)]
        In_ShowPrevMonth.Name     = "[4. MONTH] Show Prev Month Profile (Grey)";       In_ShowPrevMonth.SetYesNo(0);
        In_PrevMonthLvlMode.Name  = "[4. MONTH] Prev Month POC/VA Lines";              In_PrevMonthLvlMode.SetCustomInputStrings(lvlOpts); In_PrevMonthLvlMode.SetCustomInputIndex(0);
        In_ShowMonth.Name         = "[4. MONTH] Show Monthly Profile (Blue)";          In_ShowMonth.SetYesNo(1);
        In_MonthLvlMode.Name      = "[4. MONTH] Monthly POC/VA Lines";                 In_MonthLvlMode.SetCustomInputStrings(lvlOpts); In_MonthLvlMode.SetCustomInputIndex(0);
        In_ShowMonthVwap.Name     = "[4. MONTH] Show Monthly VWAP (Solid)";            In_ShowMonthVwap.SetYesNo(1);
        In_ShowMonthSD.Name       = "[4. MONTH] Show Monthly SD Bands";                In_ShowMonthSD.SetYesNo(0);
        In_HideRollMonthMode.Name = "[4. MONTH] Roll-Month Filter (Mar/Jun/Sep/Dec)";
        In_HideRollMonthMode.SetCustomInputStrings("Hide After Rollover (Default);Hide Entire Roll Month;Off (Always Show)");
        In_HideRollMonthMode.SetCustomInputIndex(0);

        // [5. WEEK (Orange)]
        In_ShowPrevWeek.Name      = "[5. WEEK] Show Prev Week Profile (Grey)";         In_ShowPrevWeek.SetYesNo(1);
        In_PrevWeekLvlMode.Name   = "[5. WEEK] Prev Week POC/VA Lines";                In_PrevWeekLvlMode.SetCustomInputStrings(lvlOpts); In_PrevWeekLvlMode.SetCustomInputIndex(0);
        In_ShowWeek.Name          = "[5. WEEK] Show Weekly Profile (Orange)";          In_ShowWeek.SetYesNo(1);
        In_WeekLvlMode.Name       = "[5. WEEK] Weekly POC/VA Lines";                   In_WeekLvlMode.SetCustomInputStrings(lvlOpts); In_WeekLvlMode.SetCustomInputIndex(0);
        In_ShowWeekVwap.Name      = "[5. WEEK] Show Weekly VWAP (Solid)";              In_ShowWeekVwap.SetYesNo(1);
        In_ShowWeekSD.Name        = "[5. WEEK] Show Weekly SD Bands";                  In_ShowWeekSD.SetYesNo(0);

        // [6. DAY (Purple)]
        In_ShowPrevDay.Name       = "[6. DAY] Show Prev Day Profile (Grey)";           In_ShowPrevDay.SetYesNo(1);
        In_PrevDayLvlMode.Name    = "[6. DAY] Prev Day POC/VA Lines";                  In_PrevDayLvlMode.SetCustomInputStrings(lvlOpts); In_PrevDayLvlMode.SetCustomInputIndex(0);
        In_ShowDay.Name           = "[6. DAY] Show Daily Profile (Purple)";            In_ShowDay.SetYesNo(1);
        In_DayLvlMode.Name        = "[6. DAY] Daily POC/VA Lines";                     In_DayLvlMode.SetCustomInputStrings(lvlOpts); In_DayLvlMode.SetCustomInputIndex(0);
        In_ShowDayVwap.Name       = "[6. DAY] Show Daily VWAP (Solid)";                In_ShowDayVwap.SetYesNo(1);
        In_ShowDaySD.Name         = "[6. DAY] Show Daily SD Bands";                    In_ShowDaySD.SetYesNo(0);
        In_ShowDividerLine.Name   = "[6. DAY] Show 17:00 Day Divider Lines";           In_ShowDividerLine.SetYesNo(0);

        // [7. VWAP & SD STYLE]
        In_KeepHistVwaps.Name     = "[7. VWAP & SD] Keep Historical VWAPs After Reset"; In_KeepHistVwaps.SetYesNo(1);
        In_MacroSDCount.Name      = "[7. VWAP & SD] SD Band Count (1-5)";               In_MacroSDCount.SetInt(5); In_MacroSDCount.SetIntLimits(1, 5);
        In_MacroSDOpacity.Name    = "[7. VWAP & SD] SD Band Opacity (%)";               In_MacroSDOpacity.SetInt(58); In_MacroSDOpacity.SetIntLimits(10, 100);
        In_MacroSDStyle.Name      = "[7. VWAP & SD] SD Band Line Style";
        In_MacroSDStyle.SetCustomInputStrings("Dotted;Dashed;Solid");
        In_MacroSDStyle.SetCustomInputIndex(2);
        In_ShowMacroSDLabels.Name = "[7. VWAP & SD] Show SD Right-Edge Tags";          In_ShowMacroSDLabels.SetYesNo(0);
        In_SubBarVwapMode.Name    = "[7. VWAP & SD] Exact Intra-Bar Tick VWAP";
        In_SubBarVwapMode.SetCustomInputStrings("Auto (Active On 1H-1D Bars);Always On (<= 1 Day);Off (Exact Bar-Close VAP Only)");
        In_SubBarVwapMode.SetCustomInputIndex(0);
        In_SmoothVwapSlices.Name  = "[7. VWAP & SD] Intra-Bar Tick VWAP Slices";       In_SmoothVwapSlices.SetInt(48); In_SmoothVwapSlices.SetIntLimits(8, MAX_SUB_SLICES);

        // [8. HTF CANDLE OUTLINES]
        In_ShowDayCandles.Name     = "[8. HTF CANDLES] Show Daily Candle Outlines";    In_ShowDayCandles.SetYesNo(1);
        In_ShowWeekCandles.Name    = "[8. HTF CANDLES] Show Weekly Candle Outlines";   In_ShowWeekCandles.SetYesNo(1);
        In_ShowMonthCandles.Name   = "[8. HTF CANDLES] Show Monthly Candle Outlines";  In_ShowMonthCandles.SetYesNo(1);
        In_HtfColorMode.Name       = "[8. HTF CANDLES] Outline Color Mode";
        In_HtfColorMode.SetCustomInputStrings("Bull/Bear (Green / Red);Timeframe Color (Day Purple / Week Orange / Month Blue)");
        In_HtfColorMode.SetCustomInputIndex(0);
        In_DayCandleOpacity.Name   = "[8. HTF CANDLES] Daily Outline Opacity (%)";     In_DayCandleOpacity.SetInt(78); In_DayCandleOpacity.SetIntLimits(10, 100);
        In_WeekCandleOpacity.Name  = "[8. HTF CANDLES] Weekly Outline Opacity (%)";    In_WeekCandleOpacity.SetInt(74); In_WeekCandleOpacity.SetIntLimits(10, 100);
        In_MonthCandleOpacity.Name = "[8. HTF CANDLES] Monthly Outline Opacity (%)";   In_MonthCandleOpacity.SetInt(68); In_MonthCandleOpacity.SetIntLimits(10, 100);
        In_WeekCandleStyle.Name    = "[8. HTF CANDLES] Weekly Outline Style";
        In_WeekCandleStyle.SetCustomInputStrings("Solid;Dashed;Dotted"); In_WeekCandleStyle.SetCustomInputIndex(2);
        In_MonthCandleStyle.Name   = "[8. HTF CANDLES] Monthly Outline Style";
        In_MonthCandleStyle.SetCustomInputStrings("Solid;Dashed;Dotted"); In_MonthCandleStyle.SetCustomInputIndex(1);

        // [9. CLUSTERS & DELTA]
        In_PriceDisplayMode.Name    = "[9. CLUSTERS] Price Overlay Mode";
        In_PriceDisplayMode.SetCustomInputStrings("Auto: Candles Zoomed Out -> Clusters Zoomed In;Candlesticks Always;1-Tick Clusters Always;Gold Close Line;Off");
        In_PriceDisplayMode.SetCustomInputIndex(0);
        In_ClusterMinSpacingPx.Name = "[9. CLUSTERS] Switch To Candles At Spacing <= (Px)"; In_ClusterMinSpacingPx.SetInt(45); In_ClusterMinSpacingPx.SetIntLimits(4, 200);
        In_ClusterScaleMode.Name    = "[9. CLUSTERS] Bar Width Scaling";
        In_ClusterScaleMode.SetCustomInputStrings("Per-Bar Independent;Per-Bar Shared (Delta vs Vol);Visible Range Independent");
        In_ClusterScaleMode.SetCustomInputIndex(0);
        In_ClusterVolColor.Name     = "[9. CLUSTERS] Right-Side Volume Color";
        In_ClusterVolColor.SetCustomInputStrings("Net Delta (Green/Red);Split Buy/Sell (Green/Red)");
        In_ClusterVolColor.SetCustomInputIndex(0);
        In_ClusterWidthPct.Name     = "[9. CLUSTERS] Max Width (% of Spacing)";        In_ClusterWidthPct.SetInt(85); In_ClusterWidthPct.SetIntLimits(30, 98);
        In_ClusterOCStyle.Name      = "[9. CLUSTERS] Open/Close Dot Style (>= 14px)";
        In_ClusterOCStyle.SetCustomInputStrings("Split In Gap (Close Solid L | Open Hollow R);Split In Gap (Both Solid);Centered In Gap;Off");
        In_ClusterOCStyle.SetCustomInputIndex(0);
        In_ClusterOCRadius.Name     = "[9. CLUSTERS] Open/Close Dot Radius (Px)";      In_ClusterOCRadius.SetInt(2); In_ClusterOCRadius.SetIntLimits(1, 6);
        In_ShowBarNetDelta.Name     = "[9. CLUSTERS] Show Net Delta Below Bars";       In_ShowBarNetDelta.SetYesNo(1);
        In_ShowBarMinMaxDelta.Name  = "[9. CLUSTERS] Show Max/Min Delta Below Bars";   In_ShowBarMinMaxDelta.SetYesNo(1);
        In_DeltaMinSpacingPx.Name   = "[9. CLUSTERS] Min Spacing For Delta Text (Px)"; In_DeltaMinSpacingPx.SetInt(24); In_DeltaMinSpacingPx.SetIntLimits(10, 60);
        In_DeltaLookbackBars.Name   = "[9. CLUSTERS] Tick Stats Preload Bars";         In_DeltaLookbackBars.SetInt(120); In_DeltaLookbackBars.SetIntLimits(10, 1000);
        In_ClusterFontPx.Name       = "[9. CLUSTERS] Delta Font Size";                 In_ClusterFontPx.SetInt(7); In_ClusterFontPx.SetIntLimits(6, 16);
        In_DeltaTopOffsetPx.Name    = "[9. CLUSTERS] Delta Distance Below Low (Px)";   In_DeltaTopOffsetPx.SetInt(6); In_DeltaTopOffsetPx.SetIntLimits(2, 40);
        In_DeltaRowGapPx.Name       = "[9. CLUSTERS] Delta Row Vertical Gap (Px)";     In_DeltaRowGapPx.SetInt(2); In_DeltaRowGapPx.SetIntLimits(1, 20);
        In_DeltaHorizGapPx.Name     = "[9. CLUSTERS] Delta Min Horizontal Gap (Px)";   In_DeltaHorizGapPx.SetInt(6); In_DeltaHorizGapPx.SetIntLimits(2, 40);

        // [10. SETTLEMENT & LABELS]
        In_ShowSettlement.Name     = "[10. SETT & LABELS] Show Daily Settlement";      In_ShowSettlement.SetYesNo(1);
        In_UseExchangeSett.Name    = "[10. SETT & LABELS] Use Exchange PrevClose";     In_UseExchangeSett.SetYesNo(1);
        In_SettLineStyle.Name      = "[10. SETT & LABELS] Settlement Line Style";
        In_SettLineStyle.SetCustomInputStrings("Solid;Dashed;Dotted"); In_SettLineStyle.SetCustomInputIndex(0);
        In_SettLineWidth.Name      = "[10. SETT & LABELS] Settlement Line Width (Px)"; In_SettLineWidth.SetInt(2); In_SettLineWidth.SetIntLimits(1, 6);
        In_ShowSettRange.Name      = "[10. SETT & LABELS] Show 14:59:30 High/Low";     In_ShowSettRange.SetYesNo(1);
        In_SettRangeOpacity.Name   = "[10. SETT & LABELS] 30s Range Opacity (%)";      In_SettRangeOpacity.SetInt(58); In_SettRangeOpacity.SetIntLimits(10, 100);
        In_SettRangeStyle.Name     = "[10. SETT & LABELS] 30s Range Line Style";
        In_SettRangeStyle.SetCustomInputStrings("Solid;Dashed;Dotted"); In_SettRangeStyle.SetCustomInputIndex(0);
        In_ShowCurrPriceLine.Name  = "[10. SETT & LABELS] Show Current Price Line";    In_ShowCurrPriceLine.SetYesNo(1);
        In_CurrPriceStyle.Name     = "[10. SETT & LABELS] Current Price Line Style";
        In_CurrPriceStyle.SetCustomInputStrings("Solid;Dashed;Dotted"); In_CurrPriceStyle.SetCustomInputIndex(2);
        In_ShowRightLabels.Name    = "[10. SETT & LABELS] Show Right-Edge Tags";       In_ShowRightLabels.SetYesNo(1);
        In_RightLabelShiftPx.Name  = "[10. SETT & LABELS] Right Tag Inset Left (Px)";  In_RightLabelShiftPx.SetInt(8); In_RightLabelShiftPx.SetIntLimits(0, 200);
        In_FontSizePx.Name         = "[10. SETT & LABELS] Right Tag Font Size";        In_FontSizePx.SetInt(8); In_FontSizePx.SetIntLimits(6, 16);
        In_ShowBottomLabels.Name   = "[10. SETT & LABELS] Show Profile Bottom Labels"; In_ShowBottomLabels.SetYesNo(1);
        In_ProfileLabelFontPx.Name = "[10. SETT & LABELS] Profile Bottom Font Size";   In_ProfileLabelFontPx.SetInt(7); In_ProfileLabelFontPx.SetIntLimits(6, 16);
        return;
    }

    if (sc.LastCallToFunction)
    {
        auto* pState = (AllInOneState*)sc.GetPersistentPointer(1);
        if (pState) { delete pState; sc.SetPersistentPointer(1, nullptr); }
        return;
    }

    sc.p_GDIFunction = DrawAllInOneProfiles;
    if (sc.ArraySize <= 0) return;

    auto* pState = (AllInOneState*)sc.GetPersistentPointer(1);
    if (!pState) { pState = new AllInOneState(); sc.SetPersistentPointer(1, pState); }

    uint32_t bgColor = RGB(0, 0, 0), bgW = 0;
    SubgraphLineStyles bgStyle = LINESTYLE_UNSET;
    sc.GetGraphicsSetting(sc.ChartNumber, n_ACSIL::GRAPHICS_SETTING_CHART_BACKGROUND, bgColor, bgW, bgStyle);

    const int openH             = In_OpenHour.GetInt();
    const int openM             = In_OpenMinute.GetInt();
    const int contractMode      = In_ContractStartMode.GetIndex();
    const int hideRollMonthMode = In_HideRollMonthMode.GetIndex();
    const int keepHistVwaps     = In_KeepHistVwaps.GetYesNo() ? 1 : 0;
    const double tickSize       = (sc.TickSize > 0.0) ? sc.TickSize : 0.25;
    double vaPct                = (double)In_ValueAreaPct.GetInt();
    if (vaPct < 1.0 || vaPct > 99.0) vaPct = 70.0;

    // Bar-duration detection + freeze-proof guards for 1-Day / 7-Day / Historical charts
    double barSec = (sc.SecondsPerBar > 0) ? (double)sc.SecondsPerBar : 0.0;
    if (barSec <= 0.0 && sc.ArraySize >= 2)
    {
        double minSpan = 1e18;
        const int sEnd = sc.ArraySize - 1, sBeg = std::max(1, sEnd - 8);
        for (int i = sBeg; i <= sEnd; ++i)
        {
            const double dt = (sc.BaseDateTimeIn[i].GetAsDouble() - sc.BaseDateTimeIn[i - 1].GetAsDouble()) * 86400.0;
            if (dt > 0.5 && dt < minSpan) minSpan = dt;
        }
        if (minSpan < 1e17) barSec = minSpan;
    }
    const bool isIntradayChart  = (sc.ChartDataType == INTRADAY_DATA);
    if (!isIntradayChart && barSec < 86400.0) barSec = 86400.0;
    const bool isDailyOrLarger  = (barSec >= 82800.0);  // >= 23h (1 Day+)
    const bool isAboveDaily     = (barSec > 100800.0);  // > 28h (2 Day+, 7 Day/Weekly, Monthly)
    const bool isWeeklyOrLarger = (barSec >= 500000.0); // >= ~5.8d (7 Day+)
    const bool isSubBarAutoSafe = isIntradayChart && (barSec >= 3600.0) && !isAboveDaily;
    const int  subMode          = In_SubBarVwapMode.GetIndex();
    const int  useSubVwap       = (isIntradayChart && !isAboveDaily && (subMode == 1 || (subMode == 0 && isSubBarAutoSafe))) ? 1 : 0;
    const int  smoothSlices     = std::max(8, std::min(MAX_SUB_SLICES, In_SmoothVwapSlices.GetInt()));

    const int lvlModes[P_COUNT] = {
        (int)In_PrevYearLvlMode.GetIndex(),  (int)In_YearLvlMode.GetIndex(),
        (int)In_PrevCtrLvlMode.GetIndex(),   (int)In_CtrLvlMode.GetIndex(),
        (int)In_PrevMonthLvlMode.GetIndex(), (int)In_MonthLvlMode.GetIndex(),
        (int)In_PrevWeekLvlMode.GetIndex(),  (int)In_WeekLvlMode.GetIndex(),
        (int)In_PrevDayLvlMode.GetIndex(),   (int)In_DayLvlMode.GetIndex()
    };
    uint32_t devMask = 0;
    for (int p = 0; p < P_COUNT; ++p) if (lvlModes[p] == 2) devMask |= (1u << p);

    const bool vwapEnabled[V_COUNT] = {
        (In_ShowYearVwap.GetYesNo()  || In_ShowYearSD.GetYesNo()),
        (In_ShowCtrVwap.GetYesNo()   || In_ShowCtrSD.GetYesNo()),
        (In_ShowMonthVwap.GetYesNo() || In_ShowMonthSD.GetYesNo()),
        (In_ShowWeekVwap.GetYesNo()  || In_ShowWeekSD.GetYesNo()),
        (In_ShowDayVwap.GetYesNo()   || In_ShowDaySD.GetYesNo())
    };
    uint32_t vwapEnabledMask = 0;
    for (int v = 0; v < V_COUNT; ++v) if (vwapEnabled[v]) vwapEnabledMask |= (1u << v);

    SCDateTime refDT = sc.BaseDateTimeIn[sc.ArraySize - 1];
    if (isIntradayChart)
    {
        const SCDateTime endDT = sc.GetEndingDateTimeForBarIndex(sc.ArraySize - 1);
        if (endDT > refDT) refDT = endDT;
    }
    SCDateTime winStart[P_COUNT];
    ComputeYearWindow(refDT, openH, openM, winStart[P_YEAR], winStart[P_PREV_YEAR]);
    ComputeContractWindow(refDT, contractMode, openH, openM, winStart[P_CTR], winStart[P_PREV_CTR]);
    ComputeMonthWindow(refDT, openH, openM, winStart[P_MONTH], winStart[P_PREV_MONTH]);
    ComputeWeekWindow(refDT, openH, openM, winStart[P_WEEK], winStart[P_PREV_WEEK]);
    ComputeDayWindow(sc, openH, openM, isIntradayChart, isWeeklyOrLarger, refDT, winStart[P_DAY], winStart[P_PREV_DAY]);

    bool winChanged = false;
    for (int p = 0; p < P_COUNT; ++p) if (pState->WinStart[p] != winStart[p]) { winChanged = true; break; }

    const bool rebuild = sc.IsFullRecalculation
        || sc.UpdateStartIndex == 0
        || pState->LastFinalizedBar < 0
        || sc.UpdateStartIndex <= pState->LastFinalizedBar
        || pState->LastSymbol != sc.Symbol
        || pState->LastTickSize != tickSize
        || pState->LastVaPct != vaPct
        || pState->LastOpenHour != openH
        || pState->LastOpenMin != openM
        || pState->LastContractMode != contractMode
        || pState->LastHideRollMonthMode != hideRollMonthMode
        || pState->LastKeepHistVwaps != keepHistVwaps
        || pState->LastUseSubVwap != useSubVwap
        || pState->LastSmoothSlices != smoothSlices
        || pState->LastDevMask != devMask
        || pState->LastVwapEnabledMask != vwapEnabledMask
        || winChanged;

    if (rebuild)
    {
        pState->ResetAll();
        for (int p = 0; p < P_COUNT; ++p) pState->WinStart[p] = winStart[p];
        pState->LastSymbol            = sc.Symbol;
        pState->LastTickSize          = tickSize;
        pState->LastVaPct             = vaPct;
        pState->LastOpenHour          = openH;
        pState->LastOpenMin           = openM;
        pState->LastContractMode      = contractMode;
        pState->LastHideRollMonthMode = hideRollMonthMode;
        pState->LastKeepHistVwaps     = keepHistVwaps;
        pState->LastUseSubVwap        = useSubVwap;
        pState->LastSmoothSlices      = smoothSlices;
        pState->LastDevMask           = devMask;
        pState->LastVwapEnabledMask   = vwapEnabledMask;
    }

    pState->EnsureArrays(sc.ArraySize);

    auto removeLiveBar = [&]() {
        if (!pState->LiveBarVAP.empty())
        {
            for (int p = 0; p < P_COUNT; ++p)
                if (pState->LiveProfMask & (1u << p)) pState->Prof[p].SubtractBar(pState->LiveBarVAP);
            pState->LiveBarVAP.clear();
            pState->LiveProfMask = 0;
        }
        for (int p = 0; p < P_COUNT; ++p)
        {
            if (!pState->LiveSplitApplied[p].empty())
            {
                pState->Prof[p].SubtractBar(pState->LiveSplitApplied[p]);
                pState->LiveSplitApplied[p].clear();
            }
        }
    };

    const int firstVis         = std::max(0, sc.IndexOfFirstVisibleBar);
    const int lastVis          = std::min(sc.ArraySize - 1, sc.IndexOfLastVisibleBar);
    const int barSpacing       = GetEffectiveBarSpacing(sc, firstVis, lastVis);
    const int priceMode        = In_PriceDisplayMode.GetIndex();
    const bool clustersActive  = (priceMode == 2) || (priceMode == 0 && barSpacing > In_ClusterMinSpacingPx.GetInt());
    const bool wantMinMaxDelta = isIntradayChart && !isAboveDaily
                                 && clustersActive && (In_ShowBarMinMaxDelta.GetYesNo() != 0)
                                 && (barSpacing >= In_DeltaMinSpacingPx.GetInt());
    const bool anyVwapOn       = (vwapEnabledMask != 0);
    const bool wantSubVwap     = (useSubVwap != 0) && anyVwapOn;
    const int preloadTickFrom  = std::max(0, sc.ArraySize - std::max(80, In_DeltaLookbackBars.GetInt()));
    ScidArchive scidArc; // Lazy-opened only if pre-rollover continuous bars need direct .scid reads; auto-closed on return

    auto processBar = [&](int idx, bool isLive, std::vector<std::pair<int, TickVol>>& barVAP)
    {
        const SCDateTime barDT = sc.BaseDateTimeIn[idx];

        // Period starts for this bar (used for HTF candles + persistent multi-period VWAPs)
        SCDateTime ySess, yPrev, cSess, cPrev, mSess, mPrev, wSess, wPrev;
        ComputeYearWindow(barDT, openH, openM, ySess, yPrev);
        ComputeContractWindow(barDT, contractMode, openH, openM, cSess, cPrev);
        ComputeMonthWindow(barDT, openH, openM, mSess, mPrev);
        ComputeWeekWindow(barDT, openH, openM, wSess, wPrev);
        const SCDateTime dSess = GetDailySessionStart(barDT, openH, openM);

        UpdateHtfCandleList(pState->DayCandles,   dSess, idx, isLive, sc.Open[idx], sc.High[idx], sc.Low[idx], sc.Close[idx]);
        UpdateHtfCandleList(pState->WeekCandles,  wSess, idx, isLive, sc.Open[idx], sc.High[idx], sc.Low[idx], sc.Close[idx]);
        UpdateHtfCandleList(pState->MonthCandles, mSess, idx, isLive, sc.Open[idx], sc.High[idx], sc.Low[idx], sc.Close[idx]);

        // Tick-exact split ONLY when an Intraday bar straddles a period boundary (or holds live DAY/PD on >= 7-day charts)
        if (isIntradayChart)
        {
            SCDateTime barEndDT = sc.GetEndingDateTimeForBarIndex(idx);
            if (barEndDT < barDT) barEndDT = barDT;
            SCDateTime yEnd, cEnd, mEnd, wEnd, tmpPrev;
            ComputeYearWindow(barEndDT, openH, openM, yEnd, tmpPrev);
            ComputeContractWindow(barEndDT, contractMode, openH, openM, cEnd, tmpPrev);
            ComputeMonthWindow(barEndDT, openH, openM, mEnd, tmpPrev);
            ComputeWeekWindow(barEndDT, openH, openM, wEnd, tmpPrev);
            const bool crossesBoundary = (yEnd != ySess) || (cEnd != cSess) || (mEnd != mSess) || (wEnd != wSess)
                                      || (isWeeklyOrLarger && barEndDT >= winStart[P_PREV_DAY]);
            if (crossesBoundary)
            {
                if (ProcessBoundarySplitBar(sc, idx, isLive, openH, openM, contractMode, hideRollMonthMode,
                                            keepHistVwaps, isWeeklyOrLarger, tickSize, vaPct, devMask, winStart, pState, scidArc))
                {
                    pState->BarMeta[(size_t)idx].Valid = false;
                    pState->BarTickBuilt[(size_t)idx]  = 1;
                    barVAP.clear();
                    AccumulateSettlementBar(sc, idx, isLive, openH, openM, isIntradayChart, isAboveDaily, tickSize, barVAP, pState, scidArc);
                    return;
                }
            }
        }

        const SCDateTime barVwapStart[V_COUNT] = { ySess, cSess, mSess, wSess, dSess };
        const bool monthSkewed = IsMonthSkewedByRollover(barDT, contractMode, openH, openM, hideRollMonthMode);

        // Determine membership in all 10 profiles (roll-month filter applies cleanly to both Prev Month and Current Month)
        const bool inProf[P_COUNT] = {
            (barDT >= winStart[P_PREV_YEAR]  && barDT < winStart[P_YEAR]),
            (barDT >= winStart[P_YEAR]),
            (contractMode != 3 && winStart[P_PREV_CTR] < winStart[P_CTR] && barDT >= winStart[P_PREV_CTR] && barDT < winStart[P_CTR]),
            (barDT >= winStart[P_CTR]),
            (!monthSkewed && barDT >= winStart[P_PREV_MONTH] && barDT < winStart[P_MONTH]),
            (!monthSkewed && barDT >= winStart[P_MONTH]),
            (barDT >= winStart[P_PREV_WEEK]  && barDT < winStart[P_WEEK]),
            (barDT >= winStart[P_WEEK]),
            (winStart[P_PREV_DAY] < winStart[P_DAY] && barDT >= winStart[P_PREV_DAY] && barDT < winStart[P_DAY]),
            (barDT >= winStart[P_DAY])
        };

        // Snapshot exact start-of-bar VWAP accumulators BEFORE adding this bar's volume
        BarTickMeta& meta = pState->BarMeta[(size_t)idx];
        for (int v = 0; v < V_COUNT; ++v)
        {
            const bool isNewPeriod = (pState->CurVwapPeriodId[v] == 0 || barVwapStart[v] != pState->CurVwapPeriodStart[v]);
            int pid = pState->CurVwapPeriodId[v];

            if (!isLive)
            {
                if (isNewPeriod)
                {
                    pState->VwapAcc[v].Reset();
                    pState->CurVwapPeriodStart[v] = barVwapStart[v];
                    pid = ++pState->CurVwapPeriodId[v];
                }
                meta.StartAcc[v] = pState->VwapAcc[v];
            }
            else
            {
                if (isNewPeriod)
                {
                    meta.StartAcc[v].Reset();
                    pid = pState->CurVwapPeriodId[v] + 1;
                }
                else
                {
                    meta.StartAcc[v] = pState->VwapAcc[v];
                }
            }

            const bool allowedByScope = (keepHistVwaps != 0) ? true : inProf[v * 2 + 1];
            const bool hiddenMonth    = (v == V_MONTH && monthSkewed);
            meta.InVwap[v]   = allowedByScope && !hiddenMonth && (!isWeeklyOrLarger || v != V_DAY || isLive);
            meta.PeriodId[v] = pid;
        }
        meta.Valid = true;

        ExtractBarVAP(sc, idx, barVAP);

        // Update all 10 profiles + optional developing VA/POC series
        for (int p = 0; p < P_COUNT; ++p)
        {
            pState->DevSeries[p][(size_t)idx].Valid = false;
            if (!inProf[p]) continue;
            pState->Prof[p].AddBar(barVAP);
            if (isLive) pState->LiveProfMask |= (1u << p);

            if (devMask & (1u << p))
            {
                double poc = 0.0, vah = 0.0, val = 0.0;
                if (pState->Prof[p].ComputeLevels(tickSize, vaPct, poc, vah, val))
                    pState->DevSeries[p][(size_t)idx] = { (float)poc, (float)vah, (float)val, true };
            }
        }

        // Update all 5 VWAP accumulators & bar-level series (persistent across resets)
        for (int v = 0; v < V_COUNT; ++v)
        {
            if (meta.InVwap[v])
            {
                double vw = 0.0, sd = 0.0;
                if (!isLive)
                {
                    AddBarToVwap(barVAP, tickSize, pState->VwapAcc[v]);
                    if (pState->VwapAcc[v].Compute(vw, sd))
                    {
                        pState->VwapSeries[v][(size_t)idx] = { (float)vw, (float)sd, true, meta.PeriodId[v] };
                    }
                    else pState->VwapSeries[v][(size_t)idx].Valid = false;
                }
                else
                {
                    VwapAccum tmp = meta.StartAcc[v];
                    AddBarToVwap(barVAP, tickSize, tmp);
                    if (tmp.Compute(vw, sd))
                    {
                        pState->VwapSeries[v][(size_t)idx] = { (float)vw, (float)sd, true, meta.PeriodId[v] };
                    }
                    else pState->VwapSeries[v][(size_t)idx].Valid = false;
                }
            }
            else
            {
                pState->VwapSeries[v][(size_t)idx].Valid = false;
            }
        }

        if ((wantMinMaxDelta || wantSubVwap) && (isLive || idx >= preloadTickFrom || pState->LiveTickBarIdx == idx))
            ComputeBarTickStats(sc, idx, isLive, wantMinMaxDelta, wantSubVwap, vwapEnabled, smoothSlices, tickSize, pState, scidArc);

        AccumulateSettlementBar(sc, idx, isLive, openH, openM, isIntradayChart, isAboveDaily, tickSize, barVAP, pState, scidArc);
    };

    std::vector<std::pair<int, TickVol>> tempVAP;
    for (int i = pState->LastFinalizedBar + 1; i <= sc.ArraySize - 2; ++i)
    {
        if (i == pState->LiveBarIndex) { removeLiveBar(); pState->ResetLiveSplitCache(); pState->LiveBarIndex = -1; }
        processBar(i, false, tempVAP);
        pState->LastFinalizedBar = i;
    }

    const int lastIdx = sc.ArraySize - 1;
    if (pState->LiveBarIndex == lastIdx) removeLiveBar();
    pState->LiveBarIndex = lastIdx;
    processBar(lastIdx, true, pState->LiveBarVAP);

    if (wantMinMaxDelta || wantSubVwap)
    {
        const int visLo = firstVis, visHi = std::min(sc.ArraySize - 2, lastVis);
        int filled = 0;
        for (int i = visHi; i >= visLo && filled < 16; --i)
        {
            const bool needD = wantMinMaxDelta && !pState->BarDeltas[(size_t)i].Valid;
            const bool needS = wantSubVwap && !pState->BarTickBuilt[(size_t)i];
            if (needD || needS) { ComputeBarTickStats(sc, i, false, wantMinMaxDelta, wantSubVwap, vwapEnabled, smoothSlices, tickSize, pState, scidArc); ++filled; }
        }
    }

    // Finalize levels for all 10 profiles
    for (int p = 0; p < P_COUNT; ++p)
    {
        pState->Lvl[p].Reset();
        pState->Lvl[p].HasLevels = pState->Prof[p].ComputeLevels(tickSize, vaPct, pState->Lvl[p].Poc, pState->Lvl[p].Vah, pState->Lvl[p].Val);
        if ((p % 2) == 1)
        {
            const int v = p / 2;
            if (lastIdx >= 0 && lastIdx < (int)pState->VwapSeries[v].size() && pState->VwapSeries[v][(size_t)lastIdx].Valid)
            {
                pState->Lvl[p].Vwap = (double)pState->VwapSeries[v][(size_t)lastIdx].Vwap;
                pState->Lvl[p].SD   = (double)pState->VwapSeries[v][(size_t)lastIdx].SD;
            }
        }
    }

    pState->ExchangeSettPrice = (double)sc.PreviousClose;
    pState->LastRefDT = refDT;

    RenderConfig& c = pState->Cfg;
    c.DeltaColorMode = In_DeltaColorMode.GetIndex();
    c.ProfileLayout  = In_ProfileLayout.GetIndex();
    c.ProfScaleMode  = In_ProfScaleMode.GetIndex();
    c.ProfWidthPx = In_ProfWidthPx.GetInt(); c.ProfGapPx = In_ProfGapPx.GetInt(); c.GroupGapPx = In_GroupGapPx.GetInt();
    c.LeftMarginPx = In_LeftMarginPx.GetInt(); c.RightMarginPx = In_RightMarginPx.GetInt();
    c.CurrProfOpacity = In_CurrProfOpacity.GetInt(); c.PrevProfOpacity = In_PrevProfOpacity.GetInt();
    c.ChartBg = bgColor; c.TickSize = tickSize; c.PriceDecimals = GetDecimalsFromTickSize(tickSize);

    // Sync all colors from Subgraphs tab (POC, VAH, VAL, VWAP, Edge & Label share exact same color per timeframe)
    auto makePal = [](uint32_t buyCol, uint32_t sellCol, uint32_t lvlCol) -> ProfilePalette {
        return { buyCol, sellCol, lvlCol, lvlCol, lvlCol, lvlCol, lvlCol };
    };
    const ProfilePalette prevPal = makePal((uint32_t)Sg_PrevProf.PrimaryColor, (uint32_t)Sg_PrevProf.SecondaryColor, (uint32_t)Sg_PrevLevels.PrimaryColor);
    c.Pals[P_PREV_YEAR]  = prevPal;
    c.Pals[P_YEAR]       = makePal((uint32_t)Sg_YearProf.PrimaryColor,  (uint32_t)Sg_YearProf.SecondaryColor,  (uint32_t)Sg_YearLevels.PrimaryColor);
    c.Pals[P_PREV_CTR]   = prevPal;
    c.Pals[P_CTR]        = makePal((uint32_t)Sg_CtrProf.PrimaryColor,   (uint32_t)Sg_CtrProf.SecondaryColor,   (uint32_t)Sg_CtrLevels.PrimaryColor);
    c.Pals[P_PREV_MONTH] = prevPal;
    c.Pals[P_MONTH]      = makePal((uint32_t)Sg_MonthProf.PrimaryColor, (uint32_t)Sg_MonthProf.SecondaryColor, (uint32_t)Sg_MonthLevels.PrimaryColor);
    c.Pals[P_PREV_WEEK]  = prevPal;
    c.Pals[P_WEEK]       = makePal((uint32_t)Sg_WeekProf.PrimaryColor,  (uint32_t)Sg_WeekProf.SecondaryColor,  (uint32_t)Sg_WeekLevels.PrimaryColor);
    c.Pals[P_PREV_DAY]   = prevPal;
    c.Pals[P_DAY]        = makePal((uint32_t)Sg_DayProf.PrimaryColor,   (uint32_t)Sg_DayProf.SecondaryColor,   (uint32_t)Sg_DayLevels.PrimaryColor);

    c.ShowProf[P_PREV_YEAR]  = In_ShowPrevYear.GetYesNo();  c.ShowProf[P_YEAR]  = In_ShowYear.GetYesNo();
    c.ShowProf[P_PREV_CTR]   = In_ShowPrevCtr.GetYesNo();   c.ShowProf[P_CTR]   = In_ShowCtr.GetYesNo();
    c.ShowProf[P_PREV_MONTH] = In_ShowPrevMonth.GetYesNo(); c.ShowProf[P_MONTH] = In_ShowMonth.GetYesNo();
    c.ShowProf[P_PREV_WEEK]  = In_ShowPrevWeek.GetYesNo();  c.ShowProf[P_WEEK]  = In_ShowWeek.GetYesNo();
    c.ShowProf[P_PREV_DAY]   = In_ShowPrevDay.GetYesNo();   c.ShowProf[P_DAY]   = In_ShowDay.GetYesNo();
    for (int p = 0; p < P_COUNT; ++p) c.LevelMode[p] = lvlModes[p];
    c.HideCurrentMonthProfile = IsMonthSkewedByRollover(refDT, contractMode, openH, openM, hideRollMonthMode) ? 1 : 0;

    c.ShowVwap[V_YEAR]  = In_ShowYearVwap.GetYesNo();  c.ShowSD[V_YEAR]  = In_ShowYearSD.GetYesNo();
    c.ShowVwap[V_CTR]   = In_ShowCtrVwap.GetYesNo();   c.ShowSD[V_CTR]   = In_ShowCtrSD.GetYesNo();
    c.ShowVwap[V_MONTH] = In_ShowMonthVwap.GetYesNo(); c.ShowSD[V_MONTH] = In_ShowMonthSD.GetYesNo();
    c.ShowVwap[V_WEEK]  = In_ShowWeekVwap.GetYesNo();  c.ShowSD[V_WEEK]  = In_ShowWeekSD.GetYesNo();
    c.ShowVwap[V_DAY]   = In_ShowDayVwap.GetYesNo();   c.ShowSD[V_DAY]   = In_ShowDaySD.GetYesNo();

    c.ShowDividerLine = In_ShowDividerLine.GetYesNo();
    c.DayDividerColor = (uint32_t)Sg_PriceMisc.SecondaryColor;

    c.MacroSDCount = In_MacroSDCount.GetInt(); c.MacroSDOpacity = In_MacroSDOpacity.GetInt();
    c.MacroSDStyle = In_MacroSDStyle.GetIndex(); c.ShowMacroSDLabels = In_ShowMacroSDLabels.GetYesNo();
    c.UseSubBarVwap = useSubVwap;

    // Auto-hide redundant HTF candle outlines on Daily/Weekly/Monthly charts
    c.ShowDayCandles   = (!isDailyOrLarger && In_ShowDayCandles.GetYesNo()) ? 1 : 0;
    c.ShowWeekCandles  = (!isWeeklyOrLarger && In_ShowWeekCandles.GetYesNo()) ? 1 : 0;
    c.ShowMonthCandles = ((barSec < 2200000.0) && In_ShowMonthCandles.GetYesNo()) ? 1 : 0;
    c.HtfColorMode = In_HtfColorMode.GetIndex();
    c.HtfBullColor = (uint32_t)Sg_HtfCandles.PrimaryColor; c.HtfBearColor = (uint32_t)Sg_HtfCandles.SecondaryColor;
    c.DayCandleOpacity = In_DayCandleOpacity.GetInt(); c.WeekCandleOpacity = In_WeekCandleOpacity.GetInt();
    c.MonthCandleOpacity = In_MonthCandleOpacity.GetInt();
    c.WeekCandleStyle = In_WeekCandleStyle.GetIndex(); c.MonthCandleStyle = In_MonthCandleStyle.GetIndex();

    c.PriceDisplayMode = priceMode; c.ClusterMinSpacingPx = In_ClusterMinSpacingPx.GetInt();
    c.ClusterBuyCol = (uint32_t)Sg_Clusters.PrimaryColor; c.ClusterSellCol = (uint32_t)Sg_Clusters.SecondaryColor;
    c.ClusterScaleMode = In_ClusterScaleMode.GetIndex(); c.ClusterVolColorMode = In_ClusterVolColor.GetIndex();
    c.ClusterWidthPct = In_ClusterWidthPct.GetInt();
    c.ClusterSpine = (uint32_t)Sg_ClusterMisc.PrimaryColor; c.ClusterOCCol = (uint32_t)Sg_ClusterMisc.SecondaryColor;
    c.ClusterOCStyle = In_ClusterOCStyle.GetIndex(); c.ClusterOCRadius = In_ClusterOCRadius.GetInt();
    c.ShowBarNetDelta = In_ShowBarNetDelta.GetYesNo(); c.ShowBarMinMaxDelta = In_ShowBarMinMaxDelta.GetYesNo();
    c.DeltaMinSpacingPx = In_DeltaMinSpacingPx.GetInt(); c.ClusterFontPx = In_ClusterFontPx.GetInt();
    c.DeltaTopOffsetPx = In_DeltaTopOffsetPx.GetInt(); c.DeltaRowGapPx = In_DeltaRowGapPx.GetInt();
    c.DeltaHorizGapPx = In_DeltaHorizGapPx.GetInt();
    c.PriceLineColor = (uint32_t)Sg_PriceLine.PrimaryColor;
    c.PriceLineWidth = std::max(1, std::min(4, (int)Sg_PriceLine.LineWidth));

    c.ShowSettlement = (!isAboveDaily && In_ShowSettlement.GetYesNo()) ? 1 : 0; c.UseExchangeSett = In_UseExchangeSett.GetYesNo();
    c.SettColor = (uint32_t)Sg_Settlement.PrimaryColor; c.SettRangeColor = (uint32_t)Sg_Settlement.SecondaryColor;
    c.SettLineStyle = In_SettLineStyle.GetIndex(); c.SettLineWidth = In_SettLineWidth.GetInt();
    c.ShowSettRange = In_ShowSettRange.GetYesNo(); c.SettRangeOpacity = In_SettRangeOpacity.GetInt();
    c.SettRangeStyle = In_SettRangeStyle.GetIndex();
    c.ShowCurrPriceLine = In_ShowCurrPriceLine.GetYesNo();
    c.CurrPriceColor = (uint32_t)Sg_PriceMisc.PrimaryColor; c.CurrPriceStyle = In_CurrPriceStyle.GetIndex();
    c.ShowRightLabels = In_ShowRightLabels.GetYesNo(); c.RightLabelShiftPx = In_RightLabelShiftPx.GetInt();
    c.FontSizePx = In_FontSizePx.GetInt(); c.ShowProfileBottomLabels = In_ShowBottomLabels.GetYesNo();
    c.ProfileLabelFontPx = In_ProfileLabelFontPx.GetInt();
}
