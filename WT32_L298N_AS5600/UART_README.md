# WT32 v4.6 — zapis UART i Backtrace

Ta aktualizacja dotyczy klapki WT32 pod 192.168.1.13, nie odbiornika suszarni.
Pinout, kalibracja 0–10, Wi-Fi wyłączone i mechanizmy zatrzymania pozostają.

## Kompilacja zwykłym przyciskiem Arduino IDE

1. Rozpakuj pełną paczkę. Nie otwieraj szkicu bezpośrednio wewnątrz ZIP.
2. W Arduino IDE: Szkic -> Dołącz bibliotekę -> Dodaj bibliotekę .ZIP.
   Wybierz WT32UartCapture.zip dołączony do paczki. To jednorazowa instalacja.
   Alternatywnie skopiuj arduino-library/WT32UartCapture z repozytorium do
   folderu libraries w lokalizacji szkicownika Arduino.
3. Otwórz WT32_L298N_AS5600/WT32_L298N_AS5600.ino i skopiuj do tego folderu
   swój dotychczasowy secrets.h.
4. Płytka ESP32 Dev Module, core ESP32 3.3.0, ArduinoJson 7.4.2,
   Flash 4MB, PSRAM Disabled, Minimal SPIFFS (min_spiffs) z OTA.
5. Użyj zwykłego przycisku Weryfikuj albo Szkic -> Eksportuj skompilowany program.
6. Przez stronę /update wgraj WYŁĄCZNIE WT32_L298N_AS5600.ino.bin.
   Zachowaj plik .ino.elf z tej samej kompilacji.

Biblioteka automatycznie dodaje wymaganą opcję linkera. Nie uruchamiaj
starych KOMPILUJ_UART.cmd/.ps1. Nie trzeba zmieniać platform.txt ani ustawień
innych projektów. Biblioteka jest używana tylko w szkicach, które ją dołączają.

## Pobranie raportu

Po wgraniu nagłówek strony ma v4.6 Ethernet. W historii zdarzeń kliknij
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

W v4.6 UART RX nie wykonuje komend. Wyjście TX i zapis paniki pozostają aktywne.
