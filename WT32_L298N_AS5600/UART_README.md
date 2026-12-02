# WT32 v4.5 — zapis UART i Backtrace

Ta aktualizacja dotyczy klapki WT32 pod 192.168.1.13, nie odbiornika suszarni.
Pinout, kalibracja 0–10, Wi-Fi wyłączone i mechanizmy zatrzymania pozostają.

## Kompilacja z własnym hasłem

1. Skopiuj swój dotychczasowy secrets.h do tego folderu.
2. W Arduino zainstaluj ESP32 core 3.3.0 oraz ArduinoJson 7.4.2.
3. Na Windows zamknij kompilowanie w IDE i uruchom KOMPILUJ_UART.cmd.
   Skrypt używa arduino-cli z Arduino IDE 2 lub PATH; nie zmienia globalnych plików Arduino.
4. Z folderu build-uart przez stronę /update wgraj WYŁĄCZNIE
   WT32_L298N_AS5600.ino.bin. Zachowaj plik .ino.elf z tej samej kompilacji.

Zwykły przycisk kompilacji IDE nie dodaje potrzebnych opcji linkera.
Wersja bez tych opcji celowo nie przejdzie linkowania zamiast pozornie
włączyć rejestrację, która ominęłaby komunikat paniki.

Polecenie CLI (Linux/macOS/Windows z CLI w PATH):

    arduino-cli compile --fqbn esp32:esp32:esp32:PartitionScheme=min_spiffs --build-property "compiler.c.elf.extra_flags=-Wl,--wrap=uart_hal_write_txfifo" --output-dir build-uart WT32_L298N_AS5600

## Pobranie raportu

Po wgraniu nagłówek strony ma v4.5 Ethernet. W historii zdarzeń kliknij
„Pobierz UART / Backtrace”. Adres: http://192.168.1.13/api/uart, ten sam login i hasło.
Po następnym samoczynnym restarcie zaczekaj, aż strona ponownie odpowie,
i pobierz raport przed odłączaniem zasilania.

- Przechwytywane są bajty wypisywane przez HAL UART0, w tym standardowy
  tekst paniki IDF, rejestry i Backtrace watchdoga, do 4096 bajtów.
- W obsłudze paniki nie ma zapisu flash, alokacji, blokad ani HTTP.
  Zapis trafia do RTC; dopiero następny start przy wyłączonych napędach
  sprawdza CRC i zapisuje ostatnią poprawną panikę w osobnym NVS.
- Raport po zapisie NVS przetrwa kolejne restarty i wyłączenie zasilania.
  Aktualizacja nie zmienia partycji ani istniejących danych kalibracji.
- Dodatkowo pobierane są ostatnie fragmenty wyjścia aplikacji UART z bieżącego
  uruchomienia (RAM, osobno dla rdzeni; bez gwarancji kolejności między rdzeniami).
- Raport zawiera wersję oraz SHA256 pliku ELF aplikacji z chwili paniki.
  Do zamiany adresów Backtrace na funkcje i linie potrzebny jest odpowiadający ELF.

## Ograniczenia

Nie da się odtworzyć dawnych restartów. Komunikaty ROM/bootloadera omijające
HAL, UART RX ani fizyczne zakłócenia na przewodzie nie są rejestrowane.
Zanik zasilania przed przeniesieniem RTC do NVS, reset kasujący RTC lub awaria,
która uniemożliwi uruchomienie samego panic handlera, może nie pozostawić raportu.
Przekroczenie pojemności jest jawnie oznaczone liczbą odrzuconych bajtów.
Ostatni poprawny raport NVS pozostaje, gdy nowy jest uszkodzony lub niepełny.

Rejestrator korzysta z set_arduino_panic_handler w Arduino, bez podmiany
wbudowanej obsługi paniki. Przechwytywanie UART sprawdzono względem ESP-IDF 5.5 używanego przez Arduino-ESP32 3.3.0:
panic.c wysyła tekst przez uart_hal_write_txfifo z uart_hal_iram.c.
CI sprawdza kompilację i rzeczywiste wywołania hooków w ELF; zapis na fizycznej
płytce po rzeczywistej awarii pozostaje do potwierdzenia. Ta wersja dodaje
diagnostykę; nie deklaruje usunięcia przyczyny wcześniejszego watchdoga.
