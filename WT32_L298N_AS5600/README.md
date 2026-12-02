# WT32-ETH01 — klapka 0–10, L298N, AS5600, rynna
Firmware v4.6 Ethernet-only. Ethernet 192.168.1.13/24, brama 192.168.1.1.
Wi-Fi wylaczone w tej wersji. Modbus TCP port 502, Unit 1. WWW i OTA port 80.

## Kompilacja v4.5 z zapisem UART

**Kompilacja przez Arduino IDE:** zainstaluj dolaczona biblioteke WT32UartCapture.zip,
otworz szkic i dodaj wlasny secrets.h. Zobacz UART_README.md. Biblioteka sama
dodaje opcje linkera; uzywaj zwyklego przycisku Weryfikuj lub Eksportuj program.
Po awarii pobierz /api/uart; zachowaj ELF z wlasnej kompilacji.

## Podlaczenie — bez zmian
Numery GPIO, nie numery kolejnych pinow zlacza.

| Element | WT32-ETH01 |
| --- | --- |
| L298N IN1, klapka | GPIO32 / CFG |
| L298N IN2, klapka | GPIO33 / 485_EN |
| L298N IN3, rynna | GPIO14 |
| L298N IN4, rynna | GPIO4 |
| AS5600 SDA | GPIO17 / TXD po lewej stronie |
| AS5600 SCL | GPIO5 / RXD po lewej stronie |
| AS5600 VCC | 3V3, modul zgodny z 3,3 V |
| AS5600 DIR | GND |
| Wszystkie masy | Wspolne GND ESP, enkodera, L298N i zasilacza |
| L298N OUT1/2 | Silnik klapki |
| L298N OUT3/4 | Silownik rynny |
| L298N ENA i ENB | Zworki / stan wysoki |

WT32 zasil stabilizowanym 5 V. Stosuj krotkie I2C, z dala od przewodow silnika.
IN1..IN4: po 10 kohm do GND przy sterowniku. Przy 24 V na typowym L298N
zdejmij zworke regulatora 5V-EN i osobno zasil logike 5 V zgodnie z modulem.
5V-EN i ENA/ENB to rozne zworki.
Programowanie: TX0 GPIO1 / RX0 GPIO3, poziomy 3,3 V. GPIO0 do GND tylko na
czas wejscia w tryb wgrywania; odlacz przed normalnym startem Ethernetu.

## Nowa skala i kalibracja
Na stronie nie zadaje sie juz stopni. Skala wynosi 0–10, nastawy co 0,1.
0 i 10 to zapisane przez uzytkownika pozycje klapki. 5 jest dokladnie
w polowie przejechanego zakresu; np. 2,5 to 25% zakresu.
Nie jest to kalibracja przeplywu powietrza — przeplyw moze byc nieliniowy.

1. Przytrzymuj LEWO lub PRAWO, ustaw pierwszy koniec i pusc przycisk.
2. Na postoju nacisnij „Zapisz aktualna pozycje jako 0”.
3. Podjedz recznie do drugiego konca. Podczas przejazdu enkoder musi dzialac.
4. Pusc przycisk i nacisnij „Zapisz aktualna pozycje jako 10”.
5. Zadaj np. 2,5, 5 lub 7,8 i nacisnij „Ustaw pozycje”.

Zakres i kierunek sa zapisane razem w NVS. Po restarcie pozycja jest odczytywana
z absolutnego AS5600 bez bazowania. Obslugiwany jest zakres od 1 do 350 stopni,
rowniez przez przejscie surowego odczytu 4095/0 i dluzszy niz pol obrotu.
Cel jest wybierany wewnatrz zapisanego luku, bez skrotu dookola.
Zapis nowego 0 uniewaznia stary punkt 10. Nalezy zapisac oba punkty.
Przerwa w odczycie enkodera lub restart pomiedzy zapisem 0 i 10 wymaga
ponownego rozpoczecia od 0. Blad zapisu NVS nie podmienia aktywnej kalibracji.

Po aktualizacji z v3.x stare ZERO nie jest automatycznie skala. Wymagane
jest jednorazowe zapisanie 0 i 10. Ustawienia Wi-Fi i haslo sa bez zmian.

## Ruch i testy
Klapka jedzie od razu na 100% mocy, zatrzymuje sie przy celu i wykonuje
krotkie korekty pelna moca. Nastawa ma krok 0,1 jednostki skali; mechaniczna
dokladnosc zalezy od enkodera, luzow i dobiegu napedu. Wewnetrzna tolerancja
odczytu pozostaje 0,1 stopnia, nie 0,1 jednostki skali.
STOP zatrzymuje oba napedy. Bledy enkodera, brak postepu i limit czasu
zatrzymuja pozycjonowanie. Ruch sieciowy wymaga odswiezania polecen.

Reczne LEWO/PRAWO jest trybem ustawiania, omija skale i dziala nawet bez
enkodera. Brak kontroli krancowek. Puszczenie przycisku lub brak jego
odnowienia przez 500 ms zatrzymuje test; limit nacisniecia 10 s.
Zmiana kierunku recznego wymaga 700 ms przerwy.
Zapis punktow skali wymaga postoju obu napedow i prawidlowego AS5600.

W sekcji zaawansowanej zachowano testy impulsow LEWO/PRAWO z v3.3.
To osobna kalibracja dobiegu: 3 impulsy po 150 ms, przerwy 700 ms,
wymagane minimum 8 stopni wolnego ruchu. Nie zmienia punktow skali.

## Arduino i OTA
Zachowaj pliki .ino, motion.h, error_log.h i secrets.example.h w jednym folderze szkicu.
Skopiuj swoj secrets.h. Nie publikuj hasel.
Makra: DRYER_BOOTSTRAP_WIFI, DRYER_BOOTSTRAP_WIFI_PASSWORD,
DRYER_BOOTSTRAP_OTA_PASSWORD, DRYER_WIFI_NETWORKS (JSON ssid/password).
Do 6 sieci Wi-Fi. Login WWW: admin; haslo: DRYER_BOOTSTRAP_OTA_PASSWORD.
Puste haslo lub CHANGE_ME wylacza WWW i OTA.

Arduino-ESP32 3.3.0, ArduinoJson 7.4.2.
ESP32 Dev Module, Flash 4 MB, PSRAM Disabled.
Partition Scheme: Minimal SPIFFS (1.9MB APP with OTA/190KB SPIFFS), min_spiffs.
Szkic > Eksportuj skompilowany program, a nastepnie otworz
http://192.168.1.13/update i wgraj WT32_L298N_AS5600.ino.bin.
Nie wgrywaj merged.bin, bootloader.bin ani partitions.bin przez OTA.
Po restarcie http://192.168.1.13/ i Ctrl+F5; naglowek ma v4.6 Ethernet.
ArduinoOTA rowniez dostepne, host suszarnia-klapka, to samo haslo.
Pierwsze wgranie i zmiana partycji przez USB-UART.
OTA zatrzymuje oba napedy; po restarcie nie wznawia ruchu.
Przerwany zapis zachowuje stara aplikacje, jesli nie zatwierdzono nowej partycji.
Nie ma automatycznej oceny nowego programu ani gwarancji rollback po zawieszeniu.

## Modbus TCP v4.0
Adresy ponizej liczone od zera. FC03/04/06/16, maksymalnie 3 klientow.
UWAGA: rejestry klapki 6 i 8 maja od v4.0 jednostki nowej skali,
a nie stopnie. Rejestry rynny pozostaja bez zmian.

| Adres | Dostep | Znaczenie |
| --- | --- | --- |
| 0 | RW | Rynna: 0 STOP, 1 gora, 2 dol |
| 1 | RW | PWM rynny 0..1000 |
| 2 | R | Aktualny PWM rynny |
| 3 | R | Aktualny kierunek rynny |
| 4 | R | Rynna odblokowana po STOP |
| 5 | R | Wersja 430 |
| 6 | RW | Cel klapki 0..100: 25 oznacza 2,5 |
| 7 | W | 0 STOP klapki, 1 jedz do rejestru 6, 2 zapisz 0, 3 zapisz stare tuning, 4 zapisz 10 |
| 8 | R | Pozycja skali x10, ograniczona do 0..100; 65535 gdy brak kalibracji/odczytu |
| 9 | R | Flagi: PWM gotowe 1, enkoder OK 2, oba konce zapisane 4, ruch 8, cel osiagniety 16, blad 32, OTA 64, chwilowe odzyskiwanie enkodera 128 |
| 10 | RW | Stare SPEED x10, 10..120, bez wplywu na klapke przy pelnej mocy |
| 11 | RW | Stare ACCEL x10, 10..1200, bez wplywu na klapke przy pelnej mocy |
| 12 | R | Blad: 0 brak, 1 ruch/czujnik, 2 komunikacja, 3 zapis NVS |
| 13 | RW | Heartbeat klapki, zapis w tej samej sesji TCP co GO |
| 14 | W | 1 STOP obu napedow i rozbrojenie rynny |
| 15 | R | Surowy AS5600 0..4095 |

Przyklad po kalibracji: FC16 adres6 wartosci [75,1] ustawia klapke na 7,5.
Zapisuj rejestr13 co 500 ms w tej samej sesji az do konca ruchu.
Odczyt statusu nie odnawia heartbeat. Limit klapki 10000 ms (rynna nadal 1500 ms); zamkniecie sesji lub
utrata sieci zatrzymuje nalezacy do niej ruch. WWW odnawia swoj ruch co 400 ms.
Kalibracja obu koncow i zadawanie pozycji sa tez dostepne z WWW i USB.

Rynna: zgodnosc ChuteLift suszarni zachowana. FC16 adres0 wartosci [0,0]
odblokowuje; potem co 100 ms [kierunek,PWM]. Zamkniecie sesji zatrzymuje
rynne. Przerwa kierunkow minimum 700 ms. Odbiornik suszarni juz rampuje PWM.
Automatyczne przestawianie klapki wedlug etapu palnika wymaga wywolan
nowych rejestrow z odbiornika; nie dodano tego w tej aktualizacji.

## USB i diagnostyka
115200, Nowa linia: ZERO zapis0, TEN zapis10, liczba np. 2,5 albo 7.8,
STOP, STATUS. Skala z USB rowniez wymaga obu punktow.
WWW pokazuje pozycje i cel w nowej skali, stan enkodera, kalibracje,
polecenie PWM i szczegolowy opis bledow. /api/status zachowuje techniczne
pola angle/target dla diagnostyki; nowe scale/scaleTarget sa jednostkami skali.
Polecenie WWW move przyjmuje pole scale, nie stare angle.
STOP zachowuje ostatni blad; nowe przyjete polecenie lub poprawny zapis
punktu skali go kasuje. Blad nie jest zapisywany przez restart.


## v4.1 — odzyskiwanie sieci i diagnostyka
Nie potwierdzono jeszcze przyczyny zgloszonego zawieszania po dlugim czasie.
Ta wersja usuwa brak limitu czasu w odpytywaniu WWW i brak ponownego
uruchomienia serwerow po zmianie stanu podstawowego interfejsu.

- Kazde zapytanie strony ma 2 s limitu, lacznie z pobraniem calej odpowiedzi.
  Kolejne odpytywanie ponawia sie automatycznie. Ruch nie jest ponawiany.
- Po restarcie ESP strona rozpoznaje nowe uruchomienie i przeladowuje token.
- HTTP zamyka polaczenie po odpowiedzi. Bezczynne sesje Modbus sa zwalniane
  po 30 s bez odebranych danych; istniejace heartbeat/ruch maja krotsze limity.
- Utrata lub odzyskanie Ethernetu ponownie uruchamia WWW/Modbus/ArduinoOTA,
  zamyka stare sesje i zatrzymuje napedy. Gdy Ethernet nie dziala, analogicznie
  obslugiwane jest Wi-Fi. Zmiany Wi-Fi przy zdrowym Ethernet nie resetuja serwerow.
- Dwa zadania (siec i sterowanie silnikow) sa nadzorowane watchdogiem 15 s.
  Brak postepu ktoregos zadania powoduje restart; po starcie napedy sa wylaczone.
  Przesylanie OTA odswieza watchdog w trakcie postepu, nie wylacza nadzoru.
- Diagnostyka na stronie: czas pracy, powod ostatniego resetu (w tym brownout
  i watchdog), licznik utrat Ethernetu, uruchomien serwerow, wolna/minimalna
  pamiec, najwiekszy wolny blok, stan watchdogow, wiek obiegu sterowania.
  Liczniki sieci i pamiec minimalna dotycza biezacego uruchomienia.

Kalibracja 0/10 i mapa Modbus poza numerem wersji 410 pozostaja bez zmian.
Watchdog nie rozpoznaje wszystkich awarii PHY/switcha ani braku odpowiedzi
samego stosu sieciowego, jesli petla programu nadal dziala.
Nie dodano restartow okresowych ani restartow z powodu braku klienta.
Konieczna jest dluzsza proba na fizycznej plytce. W razie awarii sprawdz
ping 192.168.1.13 i lampki RJ45; po powrocie zachowaj dane diagnostyczne.


## v4.2 Ethernet-only — test bez Wi-Fi
Wi-Fi jest calkowicie wylaczone przez WiFi.mode(WIFI_OFF). Nie sa wczytywane
sieci Wi-Fi, nie ma WiFi.begin, skanowania ani prob ponownego laczenia.
Strona pokazuje v4.2 Ethernet i Wi-Fi: wylaczone.
Dane Wi-Fi w secrets.h mozna zachowac; ta wersja ich nie uzywa.
Haslo WWW/OTA z secrets.h nadal jest wymagane.

WWW: http://192.168.1.13/; OTA: http://192.168.1.13/update przez Ethernet.
ArduinoOTA rowniez dziala tylko po Ethernecie. Adres 192.168.1.166 nie jest
dostepny w tej wersji. Uklad partycji, pinout, kalibracja NVS 0-10,
sterowanie pelna moca i mapa Modbus pozostaja bez zmian poza wersja 420.
Watchdogi i diagnostyka z v4.1 zachowane. To proba odizolowania przyczyny
zawieszania, nie potwierdzenie usuniecia usterki.

Pobierz ZIP galezi GitHub, otworz szkic w podfolderze WT32_L298N_AS5600
i dolacz swoj secrets.h. Kompiluj/eksportuj .ino.bin jak dotychczas.
Po wgraniu i Ctrl+F5 upewnij sie, ze widzisz Wi-Fi: wylaczone.
Pozostaw ping 192.168.1.13 -t na czas dluzszej proby.



## v4.3 — trwala historia bledow i zdarzen klapki
Na stronie jest nowa sekcja Historia bledow i zdarzen. Wpisy sa niezalezne
od biezacego bledu: STOP, nowe polecenie i poprawna kalibracja nie kasuja historii.
Zachowywane jest 16 ostatnich zdarzen w osobnej przestrzeni NVS flap-errors.
Kalibracja skali i impulsow nie jest modyfikowana. Wi-Fi nadal calkowicie wylaczone.

Kazdy wpis zawiera kod, opis wykrytego zdarzenia, wskazowke diagnostyczna,
numer uruchomienia, czas od startu, pierwsze/ostatnie wystapienie i licznik
powtorzen, wlasciciela sterowania i IP klienta, pozycje/cel w skali, PWM,
stan ruchu/sieci/enkodera, wiek heartbeat, ostatnich danych TCP i odczytu enkodera,
liczbe bajtow i ramek, fragment naglowka zadania Modbus, wynik I2C i rejestr,
liczbe oczekiwanych/odebranych bajtow, ostatni status/raw AS5600, etap obslugi
sieci i silnikow oraz wolna pamiec. Snapshot dotyczy pierwszego wystapienia
zgrupowanego zdarzenia. Raw/status moga byc ostatnim poprawnym odczytem,
a nie aktualna pozycja przy utracie czujnika — wskazuja to flagi i wiek odczytu.

Nie ma zegara kalendarzowego ani NTP. Czas jest liczony od startu konkretnego
uruchomienia, takze w historii poprzednich uruchomien. Log nie zawiera hasel.

Przyklady rozroznianych zdarzen:
- Brak heartbeat: kod 10, wraz z jego wiekiem, klientem i ostatnia ramka.
- Zamkniecie TCP: osobno zgloszone rozlaczenie, timeout bezczynnosci 30 s,
  niepelna ramka 500 ms, bledny naglowek MBAP i krotki zapis odpowiedzi.
- Odrzucone zadania Modbus: funkcja, Unit, adres, wyjatek protokolu i migawka.
- Utrata Ethernetu: brak linku PHY lub utrata IP przy zachowanym linku.
- I2C: kod endTransmission (0 OK, 2 NACK adresu, 3 NACK danych, 4 inny blad,
  5 timeout) oraz liczba odebranych bajtow. Status pola magnetycznego osobno.
- Bledy ruchu, kierunku, czasu dojazdu, tolerancji, inicjalizacji PWM/zadania,
  zapisu NVS i przerwanego OTA.
- Kazdy start z powodem resetu: zasilanie, brownout, watchdog, panic, OTA/software.
  Po cieplym resecie dodatkowy slad RTC pokazuje ostatnie etapy programu;
  nie jest to pelny backtrace i nie wskazuje pewnej przyczyny elektrycznej.
- Przyjete polecenia pozycji i STOP operatora jako wpisy informacyjne.

Dziennik opisuje obserwacje, a nie odgadnieta przyczyne sprzetowa. Samo
rozlaczenie TCP nie dowodzi resetu klienta; brak linku nie dowodzi uszkodzenia
kabla. Przyczyny do sprawdzenia sa oddzielone od wykrytego zdarzenia.

### Zapis i ograniczenia
RAM jest aktualizowany natychmiast. Osobne rekordy NVS maja checksum i numer
formatu; uszkodzony rekord jest pomijany. Flash jest zapisywany na postoju,
poza mutexem silnikow, nie podczas aktywnego OTA (po zatwierdzeniu mozna
zapisac kolejke przed restartem). Co najwyzej jeden rekord na 500 ms.
Powtarzajace sie zdarzenia tego samego kodu, klienta i opisu w tym samym
uruchomieniu sa grupowane; dopisywanie licznikow czeka na 2 s ciszy.
Kolejka jest ograniczona do 16 rekordow, jak sama historia.
Bardzo duza liczba roznych zdarzen przed zapisem moze nadpisac stare wpisy.

Po naglym odcieciu zasilania/zawieszeniu ostatnie oczekujace wpisy moga
nie zdazyc sie zapisac. Gdy program calkowicie staje, nie moze zapisac
instrukcji, na ktorej sie zatrzymal. Przy nastepnym starcie zapisuje powod
resetu i — jesli zachowal sie RTC — ostatni etap przed cieplym resetem.
Diagnostyka pokazuje NVS OK/BLAD, oczekujace wpisy, bledy zapisu i pominiete
uszkodzone rekordy. Awaria zapisu pozostawia log w RAM i nie powoduje petli
generowania kolejnych bledow NVS. Aktualizacja bez kasowania NVS zachowuje historie.

### WWW/API i eksport
Rozwin historie, kliknij wpis po szczegoly. Starsze wpisy pobiera kolejna
strone (8 wpisow). Otwarte szczegoly nie sa zamykane przez automatyczne
odswiezanie. Pobierz pelny dziennik JSON zapisuje do 16 wpisow do analizy.
GET /api/logs i /api/logs?before=NUMER wymagaja tego samego logowania co WWW.
GET /api/logs?download=1 udostepnia eksport JSON. Nie ma kasowania historii przez STOP.

### Dodatkowe rejestry tylko do odczytu
Dotychczasowe 0..15 zachowane, rejestr5 ma wersje 430.
16 = szczegolowy kod biezacego bledu (motionFaultReason, 0 po skasowaniu bledu),
17 = dolne 16 bitow najnowszego numeru wpisu, 18 = flagi dziennika
(1 zapis NVS gotowy/ostatni zapis OK, 2 sa oczekujace wpisy, 4 pominieto uszkodzone rekordy),
19 = kod najnowszego zdarzenia (moze byc informacyjne, niekoniecznie blad).
Pelna historia i opisy przez WWW/API.

### Kody historii
1..15: dotychczasowe szczegolowe bledy klapki i enkodera.
100 utrata Ethernetu, 101 odzyskanie Ethernetu.
111 stos TCP zglosil rozlaczenie, 112 bezczynnosc 30 s, 113 niepelny zapis TCP,
114 bledny MBAP, 115 bufor ramki, 116 niepelna ramka 500 ms,
117 zamkniecie sesji na OTA, 118 zamkniecie po zmianie sieci.
121..126: 120 + kod wyjatku Modbus.
130 zly Unit ID, 170 blad/przerwanie OTA z Update error w opisie,
171 nieudany watchdog, 172 zatwierdzone OTA.
180..184: 180 + kod ArduinoOTA.
201 odczyt enkodera odzyskany, 210 przyjete GO Modbus, 211 przyjete GO WWW,
214 STOP operatora WWW.
300 + esp_reset_reason_t: start z powodem resetu; opis zapisany w rekordzie.

Wgraj caly folder z nowym error_log.h, zachowaj secrets.h. Po OTA Ctrl+F5:
v4.3 Ethernet. Potwierdz na fizycznej plytce, ze wpisy pozostaja po restarcie.

Limit 16 szczegolowych rekordow dobrano do standardowej partycji NVS 20 KB w min_spiffs, wspolnej z ustawieniami. Nie zmieniaj partycji ani nie kasuj NVS. Polecenia GO i STOP sa osobnymi wpisami, nie sa grupowane z innymi poleceniami.


## v4.4 — potwierdzony dojazd i odzyskiwanie enkodera

- AT_TARGET (bit 16 rejestru 9) jest ustawiany dopiero po trzech różnych,
  świeżych próbkach przy PWM=0, w tolerancji, przez minimum 40 ms.
  Samo zaokrąglenie odczytu do zadanej wartości nie oznacza zakończenia ruchu.
  Klient utrzymuje sesję i heartbeat do tego potwierdzenia. Po potwierdzeniu
  zamknięcie sesji nie wywołuje błędu 11; rozłączenie podczas ruchu nadal zatrzymuje napęd.
- Pierwszy nieprawidłowy odczyt natychmiast wyłącza PWM pozycjonowania.
  Do dwóch kolejnych prób można odzyskać pomiar i kontynuować własne polecenie.
  Trzy kolejne błędy lub 200 ms nieskutecznego odzyskiwania podczas ruchu
  zatrzaskują STOP; powrót pomiaru sam nie uruchamia zatrzymanego napędu.
  Świeżość poprawnej próbki jest dodatkowo ograniczona do 100 ms.
- Odczyt AS5600: 50 Hz, 100 kHz, timeout Wire 20 ms. Transakcje wykonuje
  tylko zadanie sterowania, poza mutexem ruchu. HTTP, Modbus i USB korzystają
  z kopii pomiaru, nie odczytują magistrali. Watchdog pozostaje aktywny.
- Przy trwałym błędzie I2C na postoju: najwyżej co 5 s ponowna inicjalizacja
  i do 9 impulsów SCL, gdy SDA utknęło nisko. SCL nie jest wymuszany w stan wysoki.
  To próba odzyskania magistrali, bez gwarancji usunięcia przyczyny elektrycznej.
- Bit 128 oznacza krótkie odzyskiwanie, bez aktywnego błędu 32. Odbiornik
  rozumie ten stan od wersji 440, wstrzymuje zgodę startu i dalej odpytuje
  status. Nie wolno traktować 65535 jako pozycji podczas odzyskiwania.
- Dziennik: 202 = próba ponownej inicjalizacji magistrali, 201 = odzyskany
  poprawny odczyt, 220 = potwierdzony dojazd. Przy trwałym błędzie zachowane
  są wynik I2C i ostatnia wiarygodna pozycja.

Kalibracja i hasła pozostają w NVS. Ręczne ustawianie bez enkodera pozostaje
osobnym trybem z dotychczasowym limitem czasu. Nowa logika nie naprawi
spadków zasilania ani zakłóceń na przewodach.


## v4.6 — tolerancja komunikacji i sterowanie WWW

Heartbeat klapki: 10 s; heartbeat rynny pozostaje 1,5 s. Ręczne przytrzymanie
LEWO/PRAWO nadal wymaga odnowienia co 500 ms, limit jednego testu 10 s.
Przy utracie linku lub zamknięciu sesji napęd nadal się zatrzymuje.

Strona WWW odświeża heartbeat niezależnie od pobierania statusu (co 400 ms).
Powolna odpowiedź statusu nie zatrzymuje wysyłania heartbeat. Jeden heartbeat
naraz, timeout 1 s; zwykłe zapytania mają timeout do 5 s. Status co 1 s.

UART0 jest wyjściem diagnostycznym. RX0/GPIO3 ma podciąganie i komendy
szeregowe są wyłączone: przypadkowe dane nie uruchomią ruchu ani kalibracji.
Kalibracja i sterowanie pozostają dostępne z WWW i Modbus.

Odbiornik suszarni wymaga równoległej poprawki: odpowiedź WT32 do 4 s,
ponawianie utraconego połączenia do 30 s po potwierdzonym postoju lub 15 s przy ruchu/niepewnej pozycji. W tym czasie nie ma nowej zgody
rozpalania, faza klapki jest wstrzymana. Po odzyskaniu świeżej pozycji można
ponowić własne polecenie; automatycznie kasowane są wyłącznie zatrzymane
błędy kategorii komunikacji. Błąd enkodera, mechaniki, kalibracji lub obcy ruch
nie są ignorowane. Po przekroczeniu właściwego limitu pozostaje dotychczasowy alarm.
To tolerancja krótkich przerw, bez deklaracji naprawienia zawieszania CPU.
