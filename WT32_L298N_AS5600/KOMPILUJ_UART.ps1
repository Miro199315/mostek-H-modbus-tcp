$ErrorActionPreference = 'Stop'
try {
  $sketch = $PSScriptRoot
  if (!(Test-Path (Join-Path $sketch 'secrets.h'))) { throw 'Skopiuj dotychczasowy secrets.h do folderu szkicu. Bez niego stracisz dostep do WWW/OTA.' }
  $found = Get-Command arduino-cli -ErrorAction SilentlyContinue
  $cli = if ($found) { $found.Source } else { $null }
  $places = @(
    "$env:ProgramFiles\Arduino IDE\resources\app\lib\backend\resources\arduino-cli.exe",
    "$env:LOCALAPPDATA\Programs\Arduino IDE\resources\app\lib\backend\resources\arduino-cli.exe"
  )
  if (!$cli) { foreach ($p in $places) { if (Test-Path $p) { $cli=$p; break } } }
  if (!$cli) { throw 'Nie znaleziono arduino-cli. Zainstaluj Arduino IDE 2 lub dodaj arduino-cli do PATH.' }
  $prefix = @()
  $config = Join-Path $env:USERPROFILE '.arduinoIDE\arduino-cli.yaml'
  if (Test-Path $config) { $prefix=@('--config-file',$config) }
  $out=Join-Path $sketch 'build-uart'
  & $cli @prefix compile --fqbn 'esp32:esp32:esp32:PartitionScheme=min_spiffs' --warnings all --build-property 'compiler.c.elf.extra_flags=-Wl,--wrap=uart_hal_write_txfifo,--wrap=esp_panic_handler' --output-dir $out $sketch
  if ($LASTEXITCODE -ne 0) { throw 'Blad kompilacji. Sprawdz ESP32 core 3.3.0 i ArduinoJson 7.4.2 (instrukcja UART_README.md).' }
  $elf=Join-Path $out 'WT32_L298N_AS5600.ino.elf'
  $dump=Get-ChildItem "$env:LOCALAPPDATA\Arduino15\packages\esp32\tools" -Filter 'xtensa-esp32-elf-objdump.exe' -Recurse | Select-Object -First 1
  if (!$dump) { throw 'Nie znaleziono objdump do sprawdzenia przechwytywania. Zachowano pliki kompilacji; nie wgrywaj ich bez weryfikacji.' }
  $disassembly=(& $dump.FullName -d $elf) -join "`n"
  foreach($symbol in @('__wrap_uart_hal_write_txfifo','__wrap_esp_panic_handler')) {
    if ($disassembly -notmatch ('call\w*[^\r\n]*<'+$symbol+'>')) { throw "Brak aktywnego przechwytywania: $symbol" }
  }
  Write-Host "GOTOWE: $out\WT32_L298N_AS5600.ino.bin"
  Write-Host 'Przez OTA wgraj tylko .ino.bin. Zachowaj .ino.elf z TEJ SAMEJ kompilacji do odczytania Backtrace.'
} catch { Write-Host $_ -ForegroundColor Red; exit 1 }
