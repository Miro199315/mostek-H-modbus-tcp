import re,sys
text=open(sys.argv[1]).read()
for name in ('__wrap_uart_hal_write_txfifo','__wrap_esp_panic_handler'):
    assert re.search(r'call\w*[^\n]*<'+name+r'>',text), 'Missing active call to '+name
    found=re.search(r'^([0-9a-f]+) <'+name+r'>:',text,re.M)
    assert found and 0x40080000<=int(found[1],16)<0x400a0000, 'Hook not in ESP32 IRAM: '+name
body=re.search(r'<panic_print_char>:\n(.*?)(?=\n[0-9a-f]+ <|\Z)',text,re.S)
assert body and '__wrap_uart_hal_write_txfifo' in body[1], 'Panic UART bypasses capture hook'
print('PASS ELF: panic entry and actual panic UART writes routed through IRAM capture hooks')
