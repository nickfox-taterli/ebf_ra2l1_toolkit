package main

import (
	"context"
	"errors"
	"slices"
	"strings"
)

// 前置条件由主机按引脚表编成通道号或端口掩码, 板上只比较原始采样值.
func (a labArgs) traceRequest(p []byte) ([]byte, error) {
	mode := slices.Index([]string{"", "rising", "falling", "high", "low", "match"}, a.Trigger)
	if mode > 0 && a.Hz > 100000 {
		return nil, errors.New("触发采集最高 100 kS/s, 关闭触发可提高数字采样率")
	}
	if mode < 0 || a.TimeoutMS > 10000 || (mode > 0 && (a.Drive != "" || a.PreTrigger >= a.Samples)) {
		return nil, errors.New("触发方式或预触发长度无效, 超时最多 10000 ms, 同步逐位输出时请关闭触发")
	}
	if a.TimeoutMS == 0 {
		a.TimeoutMS = 1000
	}
	var lane byte
	var mask, value uint16
	if mode > 0 {
		names := a.Pins
		if len(names) == 0 {
			names = []string{a.Pin}
		}
		if mode == 5 {
			if p[0] == 128 || len(a.Levels) != len(names) {
				return nil, errors.New("电平组合按数字通道顺序填写 0、1、X")
			}
			for i, v := range []byte(strings.ToUpper(a.Levels)) {
				if v == 'X' {
					continue
				}
				if v != '0' && v != '1' {
					return nil, errors.New("电平组合只允许 0、1、X")
				}
				pin, _ := portCode(names[i])
				bit := uint16(1) << (pin & 15)
				mask |= bit
				if v == '1' {
					value |= bit
				}
			}
			if mask == 0 {
				return nil, errors.New("请选至少一位参与匹配")
			}
		} else {
			if a.TriggerPin == "" {
				a.TriggerPin = names[0]
			}
			idx := slices.IndexFunc(names, func(name string) bool { return strings.EqualFold(name, a.TriggerPin) })
			if idx < 0 {
				return nil, errors.New("触发脚必须在采集通道内")
			}
			if p[0] == 128 {
				if a.Threshold > 4095 {
					return nil, errors.New("触发阈值须为 0 到 4095")
				}
				lane, mask, value = byte(idx), 4095, a.Threshold
			} else {
				pin, _ := portCode(names[idx])
				mask = 1 << (pin & 15)
				value = mask
			}
		}
	}
	prefix := []byte{0x81, byte(mode), lane}
	for _, v := range []uint16{mask, value, a.PreTrigger, a.TimeoutMS} {
		prefix = le.AppendUint16(prefix, v)
	}
	return append(prefix, p...), nil
}

// 枚举顺序跟 ra_irq_events.h 一致, 固件只传编号. 最高位表示 DTC 正在接管该事件.
func resources(raw []byte) (object, error) {
	if len(raw) != 44 {
		return nil, badSize
	}
	events := strings.Fields("unused SCI0_RXI SCI0_TXI SCI0_TEI SCI0_ERI SCI1_RXI SCI1_ERI SCI9_RXI SCI9_TXI SCI9_TEI SCI9_ERI SCI2_RXI SCI2_ERI SCI3_RXI SCI3_TXI SCI3_TEI SCI3_ERI CAN0_RXM CAN0_RXF CAN0_TXM GPT0_OVF GPT6_OVF GPT9_OVF ADC120_ADI IIC1_RXI IIC1_TXI IIC1_EEI SPI0_SPTI SPI0_SPRI GPT3_OVF GPT1_CCMPA GPT2_CCMPA GPT4_CCMPA GPT5_CCMPA GPT7_CCMPA GPT8_CCMPA")
	names := []string{"空闲", "PWM", "输入捕获", "数字发生器", "ADC 采样", "数字采样", "DAC 波形", "CAN"}
	slots := []object{}
	timers := []string{}
	for i, v := range raw[:32] {
		id := int(v & 127)
		if id >= len(events) {
			return nil, badSize
		}
		if id != 0 {
			slots = append(slots, object{"IRQ": i, "Event": events[id], "DTC": v&128 != 0})
		}
	}
	for _, v := range raw[32:42] {
		if int(v) >= len(names) {
			return nil, badSize
		}
		timers = append(timers, names[v])
	}
	return object{"Timers": timers, "Events": slots, "Capture": raw[42] != 0, "TriggeredCaptureActive": raw[43] != 0}, nil
}

func (b board) capabilities(ctx context.Context) (any, error) {
	state, err := b.lab(ctx, "resources", labArgs{})
	if err != nil {
		return nil, err
	}
	pins, err := b.gpio("list", extraRequest{})
	if err != nil {
		return nil, err
	}
	mem, err := b.command("memory", options{})
	if err != nil {
		return nil, err
	}
	// 只列出仪器相关操作. 这里不隐式启动设备, 采集前可先查询引脚和内存.
	return object{
		"Resources": state,
		"Pins":      pins,
		"Memory":    mem,
		"Reserved":  []string{"SCI1", "SCI2"},
		"Capture": object{
			"ADCMaxTotalHz": 100000,
			"ADCMaxLanes":   4,
			"LogicMaxHz":    200000,
			"LogicRecord": object{"MaxHz": 5000, "MinHz": 1, "BitsPerBlock": logicBits, "ReadMaxSamples": 16384,
				"Parameters": []string{"Pins", "Hz", "Points", "FlushSeconds", "Session", "Start", "Samples", "Before"}},
			"TriggerMaxHz":  100000,
			"MaxSamples":    2048,
			"MinSamples":    2,
			"MinHz":         100,
			"LogicSamePort": true,
			"Trigger":       []string{"rising", "falling", "high", "low", "match"},
			"TimeoutMS":     []int{1, 10000},
			"ADCThreshold":  []int{0, 4095},
			"Decoders":      decoders,
			"Parameters": []string{
				"Pin", "Pins", "Hz", "Samples", "ReferenceMV", "Trigger", "TriggerPin",
				"Threshold", "PreTrigger", "TimeoutMS", "Levels", "Analyze", "Decode",
				"Baud", "UARTFormat", "Mode", "VCD", "Drive", "Pattern", "Bits",
			},
		},
		"Operations": []string{
			"capabilities", "resources", "board", "temperature", "adc", "adcCapture",
			"logicRecord", "logicStatus", "logicStop", "logicList", "logicRead",
			"adcRecord", "adcStatus", "adcStop", "scope", "decode", "dac", "dacOff", "wave",
			"waveStatus", "waveStop", "pwm", "pwmList", "pwmGroup", "pwmOff",
			"pattern", "patternStop", "patternStatus", "meter", "meterStop", "meterStatus",
			"scan", "i2c", "i2cSlave", "i2cSlaveStatus", "i2cSlaveStop", "regWrite", "regRead",
			"spi", "spiSlave", "spiSlaveStatus", "spiSlaveStop", "arm", "rule", "disarm",
		},
	}, nil
}
