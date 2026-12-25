# AllInOneProfiles for Sierra Chart

A free, open-source C++ (ACSIL) study for Sierra Chart that combines multi-timeframe 1-tick Volume Profiles, VWAPs, Daily Settlement, Higher-Timeframe Candle Outlines, and 1-tick Cluster Bars into a single study.

Built primarily for CME equity index futures (ES, MES, NQ, MNQ), and works on both back-adjusted (`[C][M]`) and non-back-adjusted (`[C]` or single-contract) Intraday charts.

## What It Shows

- **10 Volume Profiles (1-Tick Native):** Current and Previous profiles for **Yearly, Contract, Monthly, Weekly, and Daily**, complete with POC and Value Area lines.
  - *Roll-Month Filter:* By default, the Monthly profile and Monthly VWAP automatically turn off once a quarterly contract rolls over (Mar/Jun/Sep/Dec), since the new contract becomes the primary reference. You can change or disable this in the inputs.
- **Multi-Timeframe VWAPs & Standard Deviation Bands:** Yearly, Contract, Monthly, Weekly, and Daily VWAPs with configurable SD bands (`1–5`). Historical VWAPs stay plotted across period resets.
- **Daily Settlement & 30-Second Range:** Calculates the `14:59:30–15:00:00 CT` settlement price and high/low range (including early-close holidays) on **1-Day charts and lower**. Automatically hides on charts above 1 Day.
- **Higher-Timeframe Candle Outlines:** Hollow Daily, Weekly, and Monthly candle overlays drawn behind price (automatically hides redundant timeframes as you step up).
- **Auto Candles & 1-Tick Cluster Bars:** Shows clean candlesticks when zoomed out and automatically switches to 1-tick Volume/Delta cluster bars with Open/Close dots and Net / Max / Min Delta below each bar when zoomed in.
- **Full Color Customization:** Every profile, level, VWAP, candle outline, cluster, and settlement color can be changed directly in **Study Settings >> Subgraphs** without editing code.

## How to Install

1. Download `AllInOneProfiles.cpp` and copy it into your `SierraChart\ACS_Source\` folder.
2. In Sierra Chart, go to **Analysis >> Build Custom Studies DLL**.
3. Click **Select File**, choose `AllInOneProfiles.cpp`, and click **Open**.
4. In the Build window, select **Build >> Remote Build** (recommended — compiles on Sierra Chart's server with no local C++ setup required).
5. Open your chart, go to **Analysis >> Studies**, click **Add Custom Study**, and add **AllInOneProfiles**.

*Tip:* Because the study draws its own candles and cluster bars by default, you can set your chart's main price graph to **Blank** in **Chart Settings** for a clean look — or set `[9. CLUSTERS] Price Overlay Mode` to **Off** if you prefer Sierra Chart's native bars.

## Recommended Chart Settings

- **1-Tick Data Storage:** Go to **Global Settings >> Data/Trade Service Settings** and set **Intraday Data Storage Time Unit** to **1 Tick**. (Required for exact 1-tick profiles, H/L delta, and the 14:59:30 settlement window.)
- **Chart Type:** Intraday chart (`.scid`). Supports everything from short intraday bars up through **1-Day** and **7-Day** Intraday charts.
- **Session Times:** Standard CME Globex session (`17:00:00` to `16:59:59` CT). If your chart uses a different time zone, change `[1. GENERAL] Session Open Hour` in the study inputs to match your chart's session open (for example, `18` for Eastern Time).
- **Chart History / Date Range:** Use **Date Range** starting on a **Sunday open** (e.g., `12-29-2024`) on **7-Day / Weekly** charts so the 7-day bars anchor cleanly to Sunday open; **Days to Load** (such as `100` on lower timeframes with Yearly off) is fine for short-term charts. Just make sure loaded data reaches before the prior year-end if you want a full `YR` / `Y VWAP` (or 2 years back for `PY`).
- **Continuous Futures (`[C]` / `[C][M]`):** In **Global Settings >> Symbol Settings**, set the rollover method to **4 calendar days before the 3rd Friday of the contract month** for CME equity index futures so Sierra Chart's roll matches the study's default contract anchor.

## License

Free to download, compile, modify, and share for personal trading under the **PolyForm Noncommercial 1.0.0** license. Not for commercial sale or redistribution. Provided "AS IS" with no warranty.
