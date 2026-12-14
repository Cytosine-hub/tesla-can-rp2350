"""Fixed business configuration/snapshot contract; no CAN write capability."""
import struct
from business_fields import SCHEMA

FEATURE_NAMES=['自动打灯','自动变道配置','ULC配置','R79','Summon','Torque A/B/C/H','TSL9',
               'DMS策略','Continuous AP','ISA提示','国家策略','地图区域','视觉速度策略','踏板会话',
               'AP驾驶配置','灯光','自动换挡','电池预热','S3XY BLE（C3独立管理）','服务恢复','FSD设置','TLSSC']
PREVIEW_MASK=((1<<len(FEATURE_NAMES))-1)&~(1<<18)
SIZE=SCHEMA['size']

def defaults():return {f['key']:f['default'] for f in SCHEMA['fields']}

def validate(settings):
    fields=SCHEMA['fields']
    if not isinstance(settings,dict) or set(settings)!={f['key'] for f in fields}:raise ValueError('完整配置字段不匹配')
    for f in fields:
        v=settings[f['key']]
        if type(v) is not int or not f['min']<=v<=f['max']:raise ValueError('参数范围: '+f['key'])
    s=settings;v=s['vehicle'];turn=s['turn'];mask=s['preview_mask']
    if mask&~PREVIEW_MASK or sorted([s['bus_a'],s['bus_b'],s['bus_extra']])!=[0,1,2]:raise ValueError('预览掩码或总线映射')
    if not(v==0 and turn==0 and mask==0 or v==4 and turn in (1,2) or v in (1,2,3,5) and turn==1):raise ValueError('车型/转向灯类型')
    if s['ulc_off_highway'] not in (0,1,255) or s['blind_spot'] not in (0,1,2,255):raise ValueError('ULC参数')
    if s['ap_regen'] not in (1,10,20) or s['torque_mode'] not in (0,1,3,7):raise ValueError('驾驶配置')
    if s['shift_hard_speed']<s['shift_speed']:raise ValueError('换挡速度门控')
    if mask&(1<<8) and (v==1 or s['continuous_method'] not in ((1,) if v in (3,5) else (2,3))):raise ValueError('Continuous AP方法不支持该车型')
    return settings

def pack(settings):
    validate(settings);out=bytearray(SIZE);out[0]=1
    for f in SCHEMA['fields']:out[f['offset']:f['offset']+f['width']]=settings[f['key']].to_bytes(f['width'],'little')
    return bytes(out)

def unpack(data):
    used=max(f['offset']+f['width'] for f in SCHEMA['fields'])
    if len(data)!=SIZE or data[0]!=1 or any(data[used:]):raise ValueError('配置长度/schema/保留字节')
    return validate({f['key']:int.from_bytes(data[f['offset']:f['offset']+f['width']],'little') for f in SCHEMA['fields']})

def schema():
    return dict(SCHEMA,features=[dict(index=n,name=name,supported=bool(PREVIEW_MASK&(1<<n))) for n,name in enumerate(FEATURE_NAMES)])

def empty():
    return dict(supported=True,linked=True,settings=defaults(),generation=1,snapshot_ms=0,observed_frames=0,
                decisions=0,preview_supported=PREVIEW_MASK,actuators=0,last_features=0,last_frame=dict(id=0,dlc=0,bus=0,data=''),
                last_decision_ms=0,ap_state=255,ap_fresh=False,counts=[0]*len(FEATURE_NAMES),reasons=[0]*len(FEATURE_NAMES))

def snapshot(data):
    n=len(FEATURE_NAMES)
    if len(data)!=144+5*n:raise ValueError('business snapshot size')
    settings=unpack(data[:SIZE])
    gen,at,observed,decisions,caps,actuators,lastmask,lastid,lastat=struct.unpack_from('<9I',data,96)
    dlc,bus,ap,fresh=data[132:136];counts=list(struct.unpack_from('<'+str(n)+'I',data,144));reasons=list(data[144+4*n:])
    if caps!=PREVIEW_MASK or actuators or lastmask&~PREVIEW_MASK or lastid>0x7ff or dlc>8 or bus>2 or fresh>1 or any(r>6 for r in reasons):raise ValueError('business snapshot values')
    return dict(supported=True,linked=True,settings=settings,generation=gen,snapshot_ms=at,observed_frames=observed,decisions=decisions,
                preview_supported=caps,actuators=0,last_features=lastmask,last_decision_ms=lastat,
                last_frame=dict(id=lastid,dlc=dlc,bus=bus,data=data[136:136+dlc].hex().upper()),ap_state=ap,ap_fresh=bool(fresh),counts=counts,reasons=reasons)
