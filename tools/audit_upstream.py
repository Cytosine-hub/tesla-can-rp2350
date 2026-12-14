#!/usr/bin/env python3
"""Check every pinned upstream HTTP entry against the reviewed port map."""
import argparse
import hashlib
import json
from pathlib import Path
import re
ROOT=Path(__file__).resolve().parents[1]
COMMIT='81a42103e8dd2ee600f27ff3ecd1ac542802a029'
SOURCE=ROOT/'.deps/upstream-p4can'/('P4can-universal-unlock-'+COMMIT)/'web_api.h'
MAP=ROOT/'docs/upstream_routes.json'

def destination(path,method):
    if path=='/api/nag/h-variant':return 'retired','上游返回410，保留退役语义，不复活旧Mode H变体'
    if path=='/api/system/can-gpio':return 'replaced','GET /api/system/rp 实际引脚；编译期 board_config.hpp 替代P4动态GPIO'
    if path in ('/','/apple-touch-icon.png') or path.startswith('/fonts/'):return 'replaced','web/index.html 离线中文页面和系统字体；不依赖P4资源包'
    if path.startswith('/api/profile/'):return 'implemented','/api/business 的 vehicle/turn/bus_a/bus_b/bus_extra；/api/status 解码配置'
    if path.startswith('/api/wifi/'):return 'implemented','C3 /api/wifi；STA启动关闭，AP保留，密码只写入不回显'
    if path.startswith('/api/ota/') or path=='/update':return 'replaced','C3 /api/update/arm、/api/update、/api/update/rollback；两板TPFW包，RP ROM A/B、C3备用应用分区'
    if path.startswith('/api/system/'):
        names={'factory-reset':'C3 /api/system/c3 op3：清BLE后清设置并重启','reset-nvs-keep-ble':'C3 /api/system/c3 op2：清配置保留BLE身份/映射/名称','reboot':'/api/system/rp op3 和 /api/system/c3 op1 分板重启','reset-settings':'/api/system/rp op12 + C3 op2','stats':'/api/status、/api/system/rp、/api/system/c3','boot-capture.csv':'/api/system/boot 分页首次事件时间；RP阶段替代P4启动/硬启动任务','can-errors.json':'/api/system/journal；真实parse/drop/epoch差分，非TWAI寄存器/error-passive/bus-off等价','cana-tx.csv':'Research Timing 的驱动接受/拒绝及RX；无TWAI ISR级TX生命周期','canb-tx.csv':'Research Timing 的驱动接受/拒绝及RX；无TWAI ISR级TX生命周期','reset-stats':'/api/system/rp op6','reinit-can':'/api/system/rp op7；恢复真Silent'}
        key=path.rsplit('/',1)[-1]
        if key not in names:raise ValueError(path)
        return ('replaced' if key in ('boot-capture.csv','can-errors.json','cana-tx.csv','canb-tx.csv') else 'implemented'),names[key]
    if path.startswith('/api/s3xy/'):return 'implemented','C3 /api/buttons、/api/buttons/log.csv；NimBLE worker 的扫描/加密ID/订阅/B6/重连/名称/自动/映射/清日志/重置'
    if path.startswith('/api/researchcapture/') or path.startswith('/api/drivermonitor/') or path.startswith('/api/r79/timing/'):
        return 'replaced','/api/research 6模式 + /page + /segments + CSV；RP固定容量512 PRE/2048归档，报告覆盖/截断；时序区分预览/驱动接受，非ISR TX完成'
    if path.startswith('/api/lab/driver-window/'):return 'implemented','Advanced Window + /api/action 18；YL 两帧模板/P挡/时效'
    if path.startswith('/api/lab/summon-heartbeat/'):return 'implemented','Advanced SummonHeartbeat/HeartbeatValue，确认召唤状态后统一3F8合成'
    if path.startswith('/api/nag/h-profile/'):return 'implemented','Advanced Mode H 主/内部参数、/api/telemetry 的H阶段；恢复默认参数重新应用配置'
    if path.startswith('/api/blinkA/'):return 'implemented','Business BlinkDelay/Stabilize/AutoBlinker + Advanced BlinkerTxMode；单次/脉冲/按下释放'
    if path.startswith('/api/nag/'):
        return 'replaced','Business Torque A/B/C/H 与Advanced H/固定370数值/右滚轮；禁止任意CAN ID/字节选择器；/api/system/rp op6清计数'
    groups={
      '/api/lighting/':'LightingPreview、Business 灯光/刹车模式',
      '/api/service-mode/':'SettingsPolicy331设置恢复 + /api/action17 ServiceEnter339（新鲜P挡门控）',
      '/api/smartshift/':'ShiftPreview，V12/V13/V14、方向盘/刹车代次/雷达建议门控',
      '/api/fsd/':'TLSSC唯一MUX0合成及FsdValue/SuspendAp',
      '/api/driver-monitoring/':'FramePolicyComposer DMS + R79 MUX1组合',
      '/api/continuous-ap/':'ContinuousApPreview，按下/释放、模板、批次和所有权',
      '/api/isa-suppression/':'FramePolicyComposer ISA与TSL9共享计数/校验',
      '/api/summon/':'R79/Summon/TLSSC状态及迟滞门控',
      '/api/features/':'Business+Advanced 所有闭集开关，C3蓝牙独立授权',
      '/api/preheat/':'PreheatPreview082/347控制，Telemetry全部纯温控解码',
      '/api/das/':'/api/status DAS/AP/HO/NOA/速度及Research RAW',
      '/api/r79/':'R79模板/quiet时隙/截止/AP门控及Telemetry状态',
      '/api/ulc/':'FramePolicy ULC/Snooze、确认和门把手取消',
      '/api/lab/auto-lane-change/':'FramePolicy ALC/OffHighway/BlindSpot',
      '/api/vision-control/':'FramePolicy 视觉速度与共享字段组合',
      '/api/lab/vision-control/':'FramePolicy 视觉速度与共享字段组合',
      '/api/country/':'FramePolicy 国家/区域；R79授权门控',
      '/api/lab/country/':'FramePolicy 国家/区域；R79授权门控',
      '/api/pedalmap/':'SettingsPolicy 踏板会话、AP优先级、/api/action2/10/19..21',
    }
    if path=='/api/snapshot':return 'replaced','/api/business、/api/advanced、/api/telemetry 两页，按generation及数据年龄查看；Research Snapshot导出'
    for prefix,target in groups.items():
        if path.startswith(prefix):return 'implemented',target+'；/api/business 或 /api/advanced统一配置；功能默认关闭；静默测试开关关闭后可真实输出'
    raise ValueError('unmapped '+path)

def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--write',action='store_true');args=p.parse_args()
    previous=json.loads(MAP.read_text()) if MAP.exists() else None
    if not SOURCE.exists():
        if args.write or not previous:raise SystemExit('pinned source cache required')
        print('Upstream map checked: cached source absent; recorded map retained');return
    source=SOURCE.read_bytes();routes=re.findall(r'server\.on\("([^"]+)"\s*,\s*(HTTP_\w+)\s*,\s*(\w+)',source.decode())
    rows=[]
    for path,method,handler in routes:
        state,target=destination(path,method);rows.append(dict(path=path,method=method,handler=handler,status=state,port=target))
    result=dict(commit=COMMIT,web_api_sha256=hashlib.sha256(source).hexdigest(),count=len(rows),scope='software implementation or explicit platform replacement; no vehicle validation implied',routes=rows)
    if args.write:MAP.write_text(json.dumps(result,ensure_ascii=False,indent=2)+'\n')
    elif result!=previous:raise SystemExit('upstream route map changed or incomplete; inspect then --write')
    print(f'Pinned upstream HTTP routes accounted for: {len(rows)}')
if __name__=='__main__':main()
