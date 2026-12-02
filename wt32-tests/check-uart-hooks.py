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
body=re.search(r'<panic_print_char>:\n(.*?)(?=\n[0-9a-f]+ <|\Z)',text,re.S)
assert body and '__wrap_uart_hal_write_txfifo' in body[1], 'Panic UART bypasses capture hook'
print('PASS ELF: panic entry and actual panic UART writes routed through IRAM capture hooks')
