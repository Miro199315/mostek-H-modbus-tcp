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
from collections import deque
def callees(body):
    direct=re.findall(r'\b(?:call\w*|j)\s+[^\n]*<([^>+]+)(?:\+[^>]*)?>',body)
    # Xtensa long calls: the preceding literal load names the actual callee.
    indirect=re.findall(r'l32r\s+(a\d+),[^\n]*\([0-9a-f]+ <([^>+]+)>\)\n[^\n]*callx\w*\s+\1\b',body)
    return direct+[name for _,name in indirect]
def path_to_uart(root):
    queue=deque([(root,[root])]);seen=set()
    while queue and len(seen)<512:
        name,chain=queue.popleft()
        if name in seen:continue
        seen.add(name)
        if name=='__wrap_uart_hal_write_txfifo':return chain
        queue.extend((c,chain+[c]) for c in callees(blocks.get(name,'')) if c not in seen)
    raise AssertionError('No compiled UART capture path from '+root)
for root in ('esp_panic_handler','panic_print_backtrace'):
    print('PASS UART path:', ' -> '.join(path_to_uart(root)))
print('PASS ELF: Arduino panic callback and actual panic/backtrace UART writes use IRAM capture hooks')
