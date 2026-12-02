import re,sys
text=open(sys.argv[1]).read()
for name in ('__wrap_uart_hal_write_txfifo',):
    assert re.search(r'call\w*[^\n]*<'+name+r'>',text), 'Missing active call to '+name
    found=re.search(r'^([0-9a-f]+) <'+name+r'>:',text,re.M)
    assert found and 0x40080000<=int(found[1],16)<0x400a0000, 'Hook not in ESP32 IRAM: '+name
callback=re.search(r'^([0-9a-f]+) <uart_capture_panic_begin>:',text,re.M)
assert callback and 0x40080000<=int(callback[1],16)<0x400a0000, 'Panic callback not in IRAM'
assert re.search(r'call\w*[^\n]*<__wrap_esp_panic_handler>',text), 'Arduino panic wrapper not active'
assert re.search(r'call\w*[^\n]*<set_arduino_panic_handler>',text), 'Arduino panic callback not registered'
blocks={name:body for _,name,body in re.findall(r'^([0-9a-f]+) <([^>]+)>:\n(.*?)(?=^[0-9a-f]+ <|\Z)',text,re.M|re.S)}
todo=['panic_print_char'];seen=set()
while todo and len(seen)<64:
    name=todo.pop()
    if name in seen:continue
    seen.add(name)
    if name=='__wrap_uart_hal_write_txfifo':break
    for callee in re.findall(r'\b(?:call\w*|j)\s+[^\n]*<([^>+]+)(?:\+[^>]*)?>',blocks.get(name,'')):
        if callee not in seen:todo.append(callee)
if '__wrap_uart_hal_write_txfifo' not in seen:
    for name in sorted(seen):print('DISASSEMBLY',name,'\n',blocks.get(name,'missing')[:6000])
    raise AssertionError('No compiled panic UART path to capture hook')
print('PASS ELF: Arduino panic callback and actual panic UART call path use IRAM capture hooks')
