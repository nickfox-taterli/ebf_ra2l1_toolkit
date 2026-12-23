# uart_smoke.py 已经在实板上跑过一轮二进制请求.
set pagination off
target extended-remote :3333
python
def value(expr):
    return int(gdb.parse_and_eval(expr))

def check(expr, expected):
    actual = value(expr)
    if actual != expected:
        raise gdb.GdbError(f"{expr} = {actual:#x}, expected {expected:#x}")

check("*(unsigned int *)0x400", 0xffffffff)
check("*(unsigned int *)0x404", 0xffffcfe7)
check("*(unsigned int *)0xe000ed08", 0x6000)
check("*(unsigned int *)0x6000", value("(unsigned int)&g_main_stack + sizeof(g_main_stack)"))
check("*(unsigned int *)0x6004", value("(unsigned int)Reset_Handler") | 1)
check("*(unsigned int *)0x60fc", 0x54494d43)
check("*(unsigned int *)0x4001e020", 0x100)
check("*(unsigned char *)0x4001e026", 0)
check("*(unsigned char *)0x4001e03c & 1", 1)
check("*(unsigned char *)0x4001e031", 1)
check("*(unsigned char *)0x407effc4", 1)
check("*(unsigned int *)0xe000e014", 47999)
check("xSchedulerRunning", 1)
tick = value("xTickCount")
sci = "'protocol.c'::uart"
check(sci + ".actual_baud", 2_000_000)
check(sci + ".regs->SMR & 3", 0)
check(sci + ".regs->SEMR & 0x5c", 0x0c)
check(sci + ".regs->BRR", 0)
check(sci + ".regs->MDDR", 128)
check(sci + ".rx_overrun", 0)
check(sci + ".rx_error", 0)
check("'protocol.c'::rx.cra", 2061)
check(f"((unsigned int *)0x40006300)[{value(sci + '.irq_rxi')}] & 0x1000000", 0x1000000)
print("FreeRTOS minimum free heap", value("xMinimumEverFreeBytesRemaining"))
end
monitor resume
monitor sleep 50
monitor halt
python
if value("xTickCount") <= tick:
    raise gdb.GdbError("tick stalled")
print("PASS OFS, VTOR, APP vectors, clocks, FreeRTOS tick, SCI1 2 Mbaud, DTC")
end
monitor resume
detach
