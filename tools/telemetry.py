"""Typed thermal/FSM telemetry with source age; no invented sensor values."""
import struct
FIELDS=["pack_min_cx10","pack_max_cx10","pack_average_cx10","stationary_heat_kwx100","battery_flow_lpmx10","flow_reason","bms_heat_allowed","battery_heating_active","max_pack_cx10","requested_flow_lpmx4","heating_worthwhile","cell_target_cx4","hp_heat_target_w","heat_pump","battery_pump_rpm","powertrain_pump_rpm","fan_rpm","coolant_valve_mode","hp_coolant_mode","ambient_cx10","battery_inlet_cx10","powertrain_inlet_cx10","powertrain_flow_lpmx10","dcdc_cx10","charger_cx10","front_stator_c","rear_stator_c","ap_temperature_c","ui_temperature_c","front_heat_kwx100","rear_heat_kwx100","preheat_skip","preheat_auto_off","preheat_trip","preheat_body_rx","preheat_heat_witness","r79_priority","r79_reason","r79_authorized","r79_deadline_skips","continuous_ap_state","shift_state","mode_h_phase","execution_driver_accepted","execution_driver_rejected"]
def response(raw):
    if len(raw)<8 or raw[0]!=1 or raw[1]>1 or raw[3]!=len(FIELDS) or raw[2]!=len(FIELDS[raw[1]*24:raw[1]*24+24]) or len(raw)!=8+raw[2]*8:raise ValueError("telemetry shape")
    rows=[]
    for n in range(raw[2]):
        value,age=struct.unpack_from("<iI",raw,8+n*8);rows.append(dict(name=FIELDS[24*raw[1]+n],value=value,age_ms=None if age==0xffffffff else age))
    return dict(supported=True,generation=struct.unpack_from("<I",raw,4)[0],page=raw[1],rows=rows)
