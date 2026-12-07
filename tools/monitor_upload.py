"""
氣象站上傳監控程式
定時檢查 JSON API 的「觀測時間」是否持續更新，
若超過指定時間未更新則發出警告。

用法:
    python monitor_upload.py
    python monitor_upload.py --interval 300 --timeout 600
    python monitor_upload.py --log monitor.log
    python monitor_upload.py --line TOKEN  (LINE Notify 通知)
"""

import argparse
import datetime
import json
import os
import sys
import time
import logging
from urllib.request import urlopen, Request
from urllib.error import URLError
from urllib.parse import urlencode

API_URL = "https://www.cook.as.ntu.edu.tw/ntu_obs/data/ensense_gmx_data.json"
STATION_KEY = "Jinshan"
STATION_NAME = "金山"

log = logging.getLogger("monitor")


def fetch_station_data() -> tuple[datetime.datetime | None, dict]:
    """從 JSON API 取得觀測時間與氣象數值。"""
    req = Request(API_URL, headers={"User-Agent": "WeatherStationMonitor/1.0"})
    try:
        with urlopen(req, timeout=15) as resp:
            raw = json.loads(resp.read().decode("utf-8"))
    except (URLError, OSError) as e:
        log.error("無法連線: %s", e)
        return None, {}
    except (json.JSONDecodeError, KeyError) as e:
        log.error("JSON 解析失敗: %s", e)
        return None, {}

    station = raw.get(STATION_KEY, {})
    gmx = station.get("gmx551", {})
    if not gmx:
        log.error("找不到站點 %s 的資料", STATION_KEY)
        return None, {}

    obs_time = None
    time_str = gmx.get("data_time", "")
    if time_str:
        try:
            obs_time = datetime.datetime.strptime(time_str, "%Y/%m/%d %H:%M")
        except ValueError:
            pass

    data = {
        "temp": gmx.get("temp"),
        "rh": gmx.get("rh"),
        "ws": gmx.get("ws"),
        "wd": gmx.get("wd"),
        "press": gmx.get("prss"),
        "rain_10m": gmx.get("rain_10m"),
        "solar": gmx.get("solar"),
    }
    data = {k: v for k, v in data.items() if v is not None}
    return obs_time, data


def send_line_notify(token: str, msg: str):
    """透過 LINE Notify 發送訊息。"""
    try:
        data = urlencode({"message": msg}).encode()
        req = Request(
            "https://notify-api.line.me/api/notify",
            data=data,
            headers={"Authorization": f"Bearer {token}"},
        )
        with urlopen(req, timeout=10):
            pass
    except (URLError, OSError) as e:
        log.error("LINE Notify 失敗: %s", e)


def main():
    parser = argparse.ArgumentParser(description="氣象站上傳監控")
    parser.add_argument("--interval", type=int, default=300,
                        help="檢查間隔秒數 (預設 300 = 5 分鐘)")
    parser.add_argument("--timeout", type=int, default=600,
                        help="超過幾秒未更新視為異常 (預設 600 = 10 分鐘)")
    parser.add_argument("--log", type=str, default="",
                        help="同時寫入 log 檔案路徑 (選填)")
    parser.add_argument("--line", type=str, default="",
                        help="LINE Notify token (選填)")
    parser.add_argument("--once", action="store_true",
                        help="只檢查一次就結束")
    args = parser.parse_args()

    # 設定 logging：同時輸出到螢幕和檔案
    handlers = [logging.StreamHandler()]
    if args.log:
        os.makedirs(os.path.dirname(args.log) or ".", exist_ok=True)
        handlers.append(logging.FileHandler(args.log, encoding="utf-8"))
    logging.basicConfig(
        level=logging.INFO,
        format="%(asctime)s [%(levelname)s] %(message)s",
        datefmt="%Y-%m-%d %H:%M:%S",
        handlers=handlers,
    )

    last_obs_time = None
    last_alert_time = None
    consecutive_failures = 0

    log.info("=== 氣象站上傳監控啟動 ===")
    log.info("站點: %s | API: %s", STATION_NAME, API_URL)
    log.info("檢查間隔: %ds | 超時門檻: %ds", args.interval, args.timeout)
    if args.line:
        log.info("LINE Notify: 已啟用")

    while True:
        obs_time, data = fetch_station_data()
        now = datetime.datetime.now()

        if obs_time is None:
            consecutive_failures += 1
            log.warning("無法取得觀測時間 (連續 %d 次)", consecutive_failures)
        else:
            consecutive_failures = 0
            age = (now - obs_time).total_seconds()

            if obs_time != last_obs_time:
                data_str = " | ".join(f"{k}={v}" for k, v in data.items())
                log.info("✅ 觀測時間: %s (延遲 %.0f 秒) | %s",
                         obs_time.strftime("%H:%M"), age, data_str)
                last_obs_time = obs_time
                last_alert_time = None
            else:
                log.info("觀測時間未變: %s (距今 %.0f 秒)",
                         obs_time.strftime("%H:%M"), age)

            if age > args.timeout:
                should_alert = (
                    last_alert_time is None or
                    (now - last_alert_time).total_seconds() > 1800
                )
                if should_alert:
                    msg = (f"\n⚠️ {STATION_NAME}站異常\n"
                           f"觀測時間: {obs_time.strftime('%Y/%m/%d %H:%M')}\n"
                           f"已超過 {int(age)}秒 未更新\n"
                           f"門檻: {args.timeout}秒")
                    log.warning(msg.replace("\n", " | "))
                    if args.line:
                        send_line_notify(args.line, msg)
                    last_alert_time = now

        if consecutive_failures >= 5:
            msg = f"\n🔴 {STATION_NAME}站監控異常: 連續 {consecutive_failures} 次無法連線網頁"
            log.error(msg.replace("\n", " | "))
            if args.line and (last_alert_time is None or
                              (now - last_alert_time).total_seconds() > 1800):
                send_line_notify(args.line, msg)
                last_alert_time = now

        if args.once:
            sys.exit(0 if obs_time and (now - obs_time).total_seconds() <= args.timeout else 1)

        time.sleep(args.interval)


if __name__ == "__main__":
    main()
