# ATmega128 Fingerprint · Bluetooth Door Lock

[한국어](#atmega128-fingerprint--bluetooth-door-lock) | [English](#english-summary)

**비밀번호 · 지문 · 스마트폰 블루투스로 여는, 전원을 꺼도 잠금이 풀리지 않는 도어락**
*A door lock on ATmega128 that unifies PIN, fingerprint and Bluetooth authentication under one security policy*

ATmega128A(16MHz) 위에서 **키패드 PIN, 지문 센서, 블루투스(터미널·안드로이드 앱)** 세 가지 인증 수단을 하나의 보안 규칙으로 묶은 도어락 펌웨어입니다. 모든 수단의 실패를 하나의 카운터로 합산해 5회 실패 시 점진적으로 잠그고(30 → 60 → 120초), 이 상태를 EEPROM에 우선 저장해 **전원을 뽑았다 꽂아도 잠금이 유지**됩니다. RTC 기반 사용자별 출입 시간(자정 넘김 지원)과 정전에도 깨지지 않는 출입 기록 480건을 제공하며, 모든 동작은 **기다리지 않는(non-blocking) 슈퍼루프** 위에서 돌아가 지문 인식이나 기록 전송 중에도 키패드·LCD·서보가 멈추지 않습니다.

> 홍익대학교 전자전기융합공학과 · 임베디드 시스템 설계 텀 프로젝트 (2026년 2학기, 4인 팀)
> **담당: 지문 센서 드라이버(`fp.c`) · 블루투스 펌웨어(`bt.c`) · 안드로이드 앱 · 파트 간 통합**

---

## 목차
1. [프로젝트 개요](#1-프로젝트-개요)
2. [담당 역할](#2-담당-역할)
3. [주요 기능](#3-주요-기능)
4. [기술 스택](#4-기술-스택)
5. [하드웨어 구성](#5-하드웨어-구성)
6. [소프트웨어 아키텍처](#6-소프트웨어-아키텍처)
7. [핵심 구현](#7-핵심-구현)
8. [트러블슈팅](#8-트러블슈팅)
9. [결과](#9-결과)
10. [빌드 및 펌웨어 굽기](#10-빌드-및-펌웨어-굽기)
11. [사용 방법](#11-사용-방법)
12. [파일 구성](#12-파일-구성)
13. [한계 및 개선 방향](#13-한계-및-개선-방향)
14. [배운 점](#14-배운-점)
15. [만든 사람](#15-만든-사람)

---

## 1. 프로젝트 개요

| 항목 | 내용 |
| --- | --- |
| 기간 | 2026년 2학기 (텀 프로젝트) |
| 인원 | 4명 (파트 A~F 분담) |
| MCU | ATmega128A-AU @ 16MHz (LK EMBEDDED 보드) |
| 언어 | C99 (avr-gcc, `-Os`) |
| 인증 수단 | 키패드 PIN · 지문(JM-101B) · 블루투스 터미널 · 안드로이드 앱 |
| 결과 | 전 기능 실기 동작 확인, **Flash 17.4KB / 128KB, SRAM 약 1.9KB / 4KB** |

### 목표와 설계 원칙
| # | 목표 | 설계 원칙 |
| --- | --- | --- |
| 1 | 여러 인증 수단 지원 | 수단이 늘어도 **보안 규칙은 한 곳**(`auth_success` / `auth_fail`)에서만 처리 |
| 2 | 무차별 대입 방지 | 모든 수단의 실패를 **하나의 카운터**로 합산, 점진 잠금 |
| 3 | 전원 리셋 우회 차단 | 실패 횟수·잠금 단계를 **EEPROM에 우선 저장**, 부팅 시 복원 |
| 4 | 사후 추적 | 모든 시도를 **시각 · 사용자 · 수단 · 결과**로 기록, 정전에도 일관성 유지 |
| 5 | 반응성 | 메인 루프는 **절대 기다리지 않음** — 느린 장치(지문·EEPROM·UART)도 상태머신으로 분할 |
| 6 | 안전한 기본값 | RTC를 못 믿거나 EEPROM 값이 깨지면 **잠그는 쪽으로**(fail-secure) |

---

## 2. 담당 역할

| 파트 | 내용 | 담당 |
| --- | --- | --- |
| A | 하드웨어 · 배선 · 문 모형 | 팀원 |
| B | 기본 펌웨어 (tick, i2c, lcd, keypad, servo, led, door 상태머신, main) | 팀원 |
| **C** | **지문 센서 드라이버 `fp.c` / `fp.h`** | **본인** |
| D | EEPROM 저장 · 출입 기록 · RTC · 출입 시간 (`store.c`, `rtc.c`) | 팀원 |
| **E** | **블루투스 펌웨어 `bt.c` + 안드로이드 앱** | **본인** |
| F | 관리자 메뉴 · 통합 · 발표 | 공동 |

**파트 C — 지문 센서 드라이버**
- JM-101B(AS608 호환) 패킷 프로토콜 송수신 드라이버 작성 (헤더 `EF01`, 16비트 체크섬)
- USART1 RX 인터럽트 + 링버퍼, **9단계 바이트 단위 응답 파서**
- 비동기 인증 상태머신 (GenImg → Img2Tz → Search → LIFT), 1초 타임아웃, 3초 주기 자동 재연결
- 관리자용 지문 등록·삭제 API 선행 구현 (`fp_enroll_*`, `fp_delete_*`)

**파트 E — 블루투스 · 앱**
- 텍스트 명령 프로토콜 설계 (`$OPEN`, `$STATUS`, `$LOG`, `$TIME` + 오류 코드 10종)
- `bt.c`: USART0 RX/TX 링버퍼, 줄 조립, 명령 파서, **송신 흐름 제어**, 출입 기록 스트리밍
- 블루투스가 우회로가 되지 않도록 **키패드와 동일한 인증 경로를 재사용**하는 구조 설계
- MIT App Inventor 앱 구현 + **`.aia` 프로젝트를 PowerShell 스크립트로 자동 생성·검증**

**통합**
- 원격 열기 API `door_remote_open()` / `door_report_fail()` 추가, 지문 장애 표시(`PIN only(FP err)`)
- EEPROM 기본 사용자 변경 및 레이아웃 버전 관리(v2 → v3), 12MHz → 16MHz 클럭 전환, ISP 굽기 절차 정리
- 다른 파트 코드 수정 시 **변경표(무엇을·왜·어디를)** 를 작성해 팀에 공유하고 원본 보존

> **AI 활용:** 설계 검토, 코드 작성 보조, 디버깅 가설 정리에 Claude Code를 사용했습니다. 요구사항 결정(원격 열기 허용 조건, 관리자 전용 정책 등), 배선·실측·테스트, 문제 재현과 원인 확인은 직접 수행했습니다.

---

## 3. 주요 기능

| # | 기능 | 핵심 |
| --- | --- | --- |
| 1 | **4가지 열기 방법** | 키패드 PIN, 지문, 블루투스 터미널 `$OPEN`, 안드로이드 앱 |
| 2 | **통합 실패 카운터** | PIN · 지문 · 블루투스 실패를 합산, 5회 → LOCKOUT |
| 3 | **점진 잠금** | 30초 → 60초 → 120초, 인증에 성공해야만 단계 초기화 |
| 4 | **전원 리셋 내성** | 잠금 중 전원을 꺼도 다시 LOCKOUT으로 부팅 |
| 5 | **사용자별 출입 시간** | 시작~끝 시각, 자정 넘김(예: 22~06시) 지원. 시간 외 거부는 실패로 세지 않음 |
| 6 | **출입 기록 480건** | EEPROM 원형 버퍼, 정전에도 반쯤 쓰인 기록이 보이지 않는 구조 |
| 7 | **관리자 메뉴** | 키패드 `A` 시각 설정 · `B` 기록 조회 · `C` 출입 시간 설정 |
| 8 | **안드로이드 앱** | 2초 자동 상태 갱신, 원격 열기, 기록 조회, 폰 시각으로 RTC 동기화 |
| 9 | **장애 허용** | 지문 센서 장애 시 PIN·블루투스로 계속 동작, 자동 재연결 |

---

## 4. 기술 스택

| 분류 | 사용 기술 |
| --- | --- |
| MCU · 언어 | ATmega128A @ 16MHz, C99 (avr-gcc), AVR-libc |
| 개발 도구 | Microchip Studio 7, AVRDUDESS, Arduino Uno(ArduinoISP, STK500v1) |
| 주변장치 | JM-101B 지문 센서, HC-06 호환 BT04-A, DS3231M RTC, I2C LCD 1602(PCF8574), 4x4 키패드, MG90S 서보 |
| 통신 | USART0 9600bps(블루투스) · USART1 57600bps(지문) · TWI 100kHz(LCD·RTC) · Bluetooth SPP |
| MCU 자원 | Timer1 Fast PWM(서보), Timer3 CTC(1ms 틱), 내장 EEPROM 4KB, 인터럽트 기반 UART |
| 앱 | MIT App Inventor (Android), PowerShell(`.aia` 생성 스크립트) |
| 테스트 | PC 모의 테스트(`pc_test`), SFGDemo(지문), Serial Bluetooth Terminal |

---

## 5. 하드웨어 구성

### 5-1. 블록 다이어그램
```mermaid
flowchart LR
    subgraph MCU["ATmega128A 16MHz"]
        T1["Timer1 PWM"]
        T3["Timer3 1ms tick"]
        U0["USART0 9600"]
        U1["USART1 57600"]
        TWI["TWI I2C 100kHz"]
        PC["PORTC"]
        PA["PORTA"]
        EE[("EEPROM 4KB")]
    end
    KP["4x4 Keypad"] --- PC
    LED["LED Green/Red"] --- PA
    T1 -->|"PB5 50Hz"| SV["Servo MG90S"]
    BAT["AA x4 external"] --> SV
    U1 <-->|"PD2/PD3"| FP["Fingerprint JM-101B"]
    U0 <-->|"PE0/PE1"| BT["HC-06 BT04-A"]
    BT <-.->|"SPP"| APP["Android App"]
    TWI <-->|"PD0/PD1"| LCD["LCD 1602 PCF8574"]
    TWI <--> RTC["RTC DS3231M + battery"]
```

### 5-2. 핀 배치
| 장치 | 핀 | 비고 |
| --- | --- | --- |
| 키패드 | PC0~3 행(출력), PC4~7 열(입력, 내부 풀업) | |
| 서보 | PB5 (OC1A) | AA 4개 별도 전원, GND 공통, 470µF |
| 지문 센서 | PD2 RXD1, PD3 TXD1 | 보드 UART1 커넥터 (같은 이름끼리 연결) |
| 블루투스 | PE0 RXD0, PE1 TXD0 | 모듈 RX 쪽 1kΩ/2kΩ 분압(5V → 3.3V), **ISP 핀과 공유** |
| LCD · RTC | PD0 SCL, PD1 SDA | 같은 I2C 버스 (LCD 0x27/0x3F 자동 탐색, RTC 0x68) |
| LED | PA0 초록(열림), PA1 빨강(실패·잠금) | 330Ω |

### 5-3. 16MHz 기준 타이밍 계산
모든 값은 `F_CPU`에서 매크로로 계산되며, 12MHz → 16MHz 보드 변경 시에도 상수 수정 없이 이식되었습니다.

| 항목 | 설정 | 계산 |
| --- | --- | --- |
| 1ms 틱 | Timer3 CTC, 분주 8, OCR3A = 1999 | 16MHz / 8 = 2MHz → 2000클럭 = **1ms** |
| 서보 PWM | Timer1 Fast PWM 모드 14, 분주 8, ICR1 = 39999 | 40000클럭 = **20ms (50Hz)** |
| 지문 UART | U2X = 1, UBRR1 = 34 | 16M / (8 · 35) = 57143bps → **오차 −0.8%** (U2X=0이면 +2.1%) |
| 블루투스 UART | U2X = 0, UBRR0 = 103 | 16M / (16 · 104) = 9615bps → **오차 +0.16%** |
| I2C | TWBR = 72, 분주 1 | 16M / (16 + 2 · 72) = **100kHz** |

### 5-4. 퓨즈
| 퓨즈 | 값 | 의미 |
| --- | --- | --- |
| Low | 0x3F | 외부 크리스탈 16MHz |
| High | 0xC1 | **EESAVE on** (다시 구워도 EEPROM 유지), JTAG off, CKOPT on |
| Extended | 0xFF | M103C off (ATmega128 모드) |
| BOD | 4.0V | 전압 강하 시 리셋 |

---

## 6. 소프트웨어 아키텍처

### 6-1. 논블로킹 슈퍼루프
- `_delay_ms()`를 쓰지 않습니다. 각 `xxx_task()`는 **할 일이 있으면 조금만 하고 바로 리턴**합니다.
- 시간 비교는 1ms 틱 `millis()`와 unsigned 뺄셈(`now - t0 >= 간격`)으로 오버플로에도 안전합니다.
- UART는 **인터럽트 + 링버퍼**로 받고, 해석은 메인 루프에서 합니다.

```c
int main(void) {
    led_init(); keypad_init(); servo_init(); tick_init(); i2c_init();
    fp_init();                               // USART1 (지문)
    sei();
    lcd_init(); store_init(); door_init();   // EEPROM에서 실패 횟수 복원
    while (1) {
        keypad_task();   // 10ms마다 스캔 + 디바운싱
        fp_task();       // 지문 상태머신
        bt_task();       // 블루투스 명령
        log_task();      // EEPROM 1바이트씩 쓰기
        door_task();     // 메인 상태머신
        servo_task();    // 20ms마다 2°씩 이동
        ui_task();       // 화면 내용·LED 결정
        lcd_task();      // 바뀐 글자 1개만 LCD로 전송
    }
}
```

### 6-2. 모듈 구성
| 파일 | 역할 |
| --- | --- |
| `main.c` | 초기화, 슈퍼루프 |
| `tick.c` | Timer3 1ms 인터럽트, `millis()` |
| `keypad.c` | 4x4 스캔, 3회 연속 일치 디바운싱, 8칸 키 큐 |
| `lcd.c` / `i2c.c` | PCF8574 4비트 LCD, 화면 버퍼 차분 전송 |
| `servo.c` | Timer1 하드웨어 PWM, 목표 각도까지 천천히 이동 |
| `led.c` | 초록/빨강 LED, `millis()` 기반 깜빡임 |
| `door.c` | 문 상태머신, PIN 입력, 실패·잠금, 관리자 메뉴 A/B/C, 화면 |
| `fp.c` | 지문 센서 패킷 통신, 인증·등록·삭제 상태머신 |
| `store.c` | EEPROM 사용자 테이블, 실패 횟수, 출입 기록, 쓰기 큐 |
| `rtc.c` | DS3231M 읽기·설정, 시각 32비트 압축, 출입 시간 판단 |
| `bt.c` | USART0 명령 파서, 응답, 기록 스트리밍 |
| `iface.h` | 파트 간 공통 인터페이스 |

### 6-3. 파트 간 인터페이스 (`iface.h`)
4명이 병렬로 개발할 수 있도록 모듈 간 약속을 헤더 하나로 고정했습니다.
```c
#define AUTH_NONE (-1)   // 아직 결과 없음
#define AUTH_FAIL (-2)   // 인증 실패,  0 이상 = user_id
int8_t  fp_result(void);                     // 새 결과를 한 번만 돌려줌
int8_t  pin_check(const char *pin);          // 맞으면 user_id
uint8_t access_allowed(uint8_t user_id);     // 지금 출입 가능한 시간이면 1
void    log_add(uint8_t user_id, uint8_t method, uint8_t ok);
void    fail_load(uint8_t *count, uint8_t *level);
void    fail_save(uint8_t count, uint8_t level);
uint8_t door_state(void);
```

---

## 7. 핵심 구현

### 7-1. 문 상태머신
```mermaid
stateDiagram-v2
    [*] --> LOCKED : door_init (fail < 5)
    [*] --> LOCKOUT : door_init (EEPROM says locked)
    LOCKED --> OPENING : auth success (PIN / FP / BT)
    OPENING --> OPEN : servo reached target
    OPEN --> CLOSING : 5 s elapsed
    CLOSING --> LOCKED : servo at 0 deg
    LOCKED --> LOCKOUT : 5 failures
    LOCKOUT --> LOCKED : 30 / 60 / 120 s elapsed
```
- **LOCKED 상태에서만** 입력을 받습니다. 다른 상태에서는 키 입력과 지문 결과를 버립니다.
- 관리자 메뉴(A 시각, B 기록, C 출입 시간)는 LOCKED 안의 하위 모드이며, 30초 무입력 시 자동으로 빠져나옵니다.

### 7-2. 하나로 통합된 인증 경로
세 수단이 **같은 함수**를 거치기 때문에 수단마다 규칙이 달라질 수 없습니다. 블루투스 원격 열기도 서보를 직접 돌리지 않고 `door_remote_open()` → `auth_success()`를 재사용합니다.
```mermaid
flowchart TD
    K["Keypad PIN + #"] -->|"pin_check"| R{"result"}
    F["Fingerprint fp_result"] --> R
    B["BT OPEN with admin PIN"] -->|"door_remote_open"| S
    R -->|"id >= 0"| S["auth_success(id, method)"]
    R -->|"AUTH_FAIL"| X["auth_fail(method)"]
    S --> U{"user exists?"}
    U -->|"no"| X
    U -->|"yes"| W{"access_allowed?"}
    W -->|"no"| D["log DENIED, count unchanged"]
    W -->|"yes"| O["reset fail count, log OK, open servo"]
    X --> C["fail +1, log FAIL, Wrong n/5"]
    C --> L{"fail >= 5?"}
    L -->|"yes"| LO["LOCKOUT, lock level +1"]
```

### 7-3. 실패 횟수 제한과 전원 리셋 우회 차단
**공격 시나리오:** 4번 틀린 뒤 전원을 껐다 켜서 카운터를 초기화 → 무한 시도.

| 대응 | 구현 |
| --- | --- |
| 즉시 저장 | 실패할 때마다 `fail_save()`로 실패 횟수·잠금 단계를 EEPROM에 저장 |
| 우선순위 | 이 두 값은 출입 기록 큐보다 **먼저** 쓰도록 우선 플래그(`P_FAIL`, `P_LOCK`) 처리 |
| 부팅 복원 | `door_init()`이 값을 읽어 잠금 중이었으면 **LOCKOUT부터 시작** |
| fail-secure | EEPROM 값이 깨져 5보다 크면 잠금 쪽으로 보정 |
| 재굽기 내성 | EESAVE 퓨즈로 펌웨어를 다시 구워도 유지 |
| 점진 잠금 | `lockout_ms[] = {30000, 60000, 120000}`, 잠금이 끝나도 단계는 유지 → 성공해야만 초기화 |

```c
void door_init(void) {
    fail_load(&fail_count, &lock_level);
    if (fail_count >= FAIL_LIMIT && lock_level > 0) {     // 잠금 중 전원이 꺼졌음
        lock_dur = lockout_ms[min(lock_level - 1, 2)];
        set_state(ST_LOCKOUT);
    } else set_state(ST_LOCKED);
}
```

### 7-4. 지문 센서 드라이버 (`fp.c`)
**패킷 형식** (AS608 / JM-101B, 57600bps)
```
EF 01 | FF FF FF FF | PID | LEN(2) | 명령/확인코드 + 데이터 | SUM(2)
헤더    주소          01=명령, 07=응답
SUM = PID + LEN_H + LEN_L + 내용 바이트 합 (하위 16비트)
```

| 명령 | 코드 | 용도 |
| --- | --- | --- |
| GenImg | 0x01 | 손가락 촬영 (응답 02 = 손가락 없음) |
| Img2Tz | 0x02 | 이미지 → 특징점 |
| Search | 0x04 | 0~15번 템플릿 검색 → 일치 번호 |
| RegModel / Store | 0x05 / 0x06 | 등록 (두 번 촬영 → 템플릿 저장) |
| Delete | 0x0C | 삭제 |
| ReadSysPara | 0x0F | 센서 연결 확인 |

**응답 파서:** 링버퍼에서 1바이트씩 꺼내 `EF → 01 → 주소 4 → PID(07) → 길이 2 → 내용 → 체크섬 2`의 9단계로 해석합니다. 체크섬 불일치나 순서 이탈 시 처음부터 재동기화하고, 완성된 패킷만 "응답 도착"으로 표시합니다.

**비동기 인증 상태머신**
```mermaid
stateDiagram-v2
    IDLE --> A_IMG : every 300 ms, only when LOCKED
    A_IMG --> IDLE : 02 no finger
    A_IMG --> A_TZ : 00 then Img2Tz
    A_TZ --> A_SRCH : 00 then Search 0-15
    A_TZ --> IDLE : blurry
    A_SRCH --> LIFT : 00 id found / 09 AUTH_FAIL
    LIFT --> LIFT : finger still on sensor
    LIFT --> IDLE : 02 finger lifted
    IDLE --> ERR : 1 s no response
    ERR --> BOOT : retry after 3 s
```
- **명령 하나 보내고 즉시 리턴** → 센서가 수백 ms 처리하는 동안에도 키패드·LCD·서보가 멈추지 않습니다.
- **LIFT 상태:** 결과를 낸 뒤 손가락을 뗄 때까지 재인증하지 않아, 오래 대고 있어도 **실패는 1회만** 셉니다.
- **결과 1회 소비:** `fp_result()`는 결과를 돌려준 즉시 `AUTH_NONE`으로 지워 이중 처리를 원천 차단합니다.
- **지문 번호 = 사용자 번호:** 매핑 테이블 없이 바로 권한·출입 시간을 조회합니다.
- **장애 허용:** 1초 무응답 → `PIN only(FP err)` 표시 → 3초마다 `ReadSysPara`로 재연결. PIN·블루투스는 계속 동작합니다.

### 7-5. EEPROM 저장과 출입 기록 (`store.c`)
**메모리 맵 (내장 EEPROM 4KB)**
| 주소 | 내용 |
| --- | --- |
| 0x000 ~ 0x001 | 매직 `'D'`, 레이아웃 버전 (다르면 초기화) |
| 0x002 ~ 0x003 | 실패 횟수, 잠금 단계 |
| 0x004 | 기록 epoch (초기화 시 +1 → 옛 기록 무효) |
| 0x010 ~ 0x09F | 사용자 16명 × 9바이트 (valid, role, fp_id, start_hour, end_hour, PIN BCD 4바이트) |
| 0x100 ~ 0xFFF | 출입 기록 **480건 × 8바이트** 원형 버퍼 |

**논블로킹 쓰기 큐:** EEPROM 1바이트 쓰기는 약 8.5ms가 걸려, 기록 1건을 바로 쓰면 루프가 약 70ms 멈춥니다. 모든 쓰기를 **RAM 큐(64칸)** 에 넣고 `log_task()`가 EEPROM이 준비됐을 때 1바이트씩만 씁니다. 같은 값이면 쓰지 않아 수명(10만 회)을 아낍니다.

**기록 1건 구조와 정전 안전성**
```
[0..3] 시각 (32비트 압축, 0 = 모름)
[4]    user_id (0xFF = 알 수 없음)
[5]    bit0~1 수단(PIN/FP/BT) | bit2~3 결과(FAIL/OK/DENIED) | bit4~7 epoch
[6..7] 순번 (0 ~ 65279)
```
쓰는 순서는 **① 순번 칸을 먼저 0xFF로 무효화 → ② 내용 → ③ 순번을 마지막에** 입니다. 쓰는 도중 전원이 꺼지면 순번이 무효라 그 칸은 무시되므로 **반쯤 쓰인 기록이 절대 보이지 않습니다.**

**원형 버퍼 위치 복원:** "다음 쓸 위치"를 따로 저장하지 않습니다(한 바이트만 계속 써서 수명이 닳기 때문). 부팅 때 480칸의 순번을 훑어 최신 기록을 찾습니다. 순번 범위를 **65280 = 480 × 136**으로 잡아 한 바퀴 돌아도 `칸 번호 = 순번 % 480`이 유지되며, epoch(4비트)와 유휴 시간 scrub으로 초기화 전 기록이 되살아나지 않게 했습니다.

### 7-6. RTC와 시간대별 출입 권한 (`rtc.c`)
- DS3231M(I2C 0x68)의 **OSF 비트**로 시계 정지 이력을 감지 → 시각을 못 믿으면 LCD 시계 끝에 `?` 표시
- 12시간 모드여도 24시간으로 변환, 범위 밖 값은 통신 잡음으로 보고 실패 처리, 요일은 Sakamoto 방법으로 계산
- 기록용 시각은 **년 6 | 월 4 | 일 5 | 시 5 | 분 6 | 초 6** 비트로 32비트에 압축

```c
uint8_t in_window(uint8_t now, uint8_t s, uint8_t e) {
    if (s == HOUR_ANY) return 1;               // 0xFF = 제한 없음
    if (s <= e) return (now >= s && now < e);  // 예: 9~18시
    return (now >= s || now < e);              // 자정 넘김, 예: 22~6시
}
```
- 관리자는 항상 허용, 시각을 모를 때 시간 제한 사용자는 **거부**(`RTC_FAIL_ALLOW = 0`, fail-secure)
- 시간 외 거부는 `LOG_DENIED`로 기록하되 **실패 횟수에는 넣지 않음** — 권한자가 시간을 착각한 것이지 공격이 아니기 때문

### 7-7. 블루투스 프로토콜 (`bt.c`)
```
안드로이드 앱 ─ SPP ─ HC-06 호환 모듈 ─ UART 9600 8N1 ─ USART0 (PE0/PE1)
```
사람이 터미널 앱으로 직접 입력해 시연할 수 있도록 **텍스트 프로토콜**로 설계했습니다 (`$`로 시작, CR/LF로 끝).

| 명령 | 응답 | 권한 |
| --- | --- | --- |
| `$STATUS` | `ST,LOCKED,0,12/08 19:15` | 누구나 |
| `$OPEN,<PIN>` | `OK` / `ERR,…` | 관리자, 문 LOCKED일 때만 |
| `$LOG,<N>,<PIN>` | `L,번호,시각,id,수단,결과` × N → `END` | 관리자 |
| `$TIME,<YYMMDDhhmm[ss]>,<PIN>` | `OK` / `ERR,TIME` | 관리자 |
| `$HOURS,<id>[,SS,EE \| ,ANY],<PIN>` | `HOURS,…` / `OK,HOURS,…` | 관리자 |

**구현 포인트**
| 항목 | 구현 |
| --- | --- |
| 수신 | RX 인터럽트 → **64바이트 링버퍼**. 프레임 오류(FE)·오버런(DOR) 바이트 폐기, RX 핀 내부 풀업으로 모듈 분리 시 잡음 차단 |
| 줄 조립 | `$` 수신 시 새 줄 시작 → 연결 순간의 쓰레기 문자 자동 무시. 40자 초과는 `ERR,FMT` |
| 송신 흐름 제어 | **128바이트 TX 링버퍼 + UDRE 인터럽트.** 응답 한 줄(최대 48B)이 들어갈 자리가 있을 때만 다음 명령을 처리 → 기다리지도, 응답이 잘리지도 않음 |
| 기록 스트리밍 | `$LOG,480`은 약 15KB. TX 버퍼에 자리가 날 때마다 한 줄씩 생성(`log_step`) → 9600bps로 십여 초 전송하는 동안에도 키패드·지문 정상 동작 |

**보안 규칙 — "블루투스가 우회로가 되면 안 된다"**
| 규칙 | 구현 |
| --- | --- |
| 실패는 같은 카운터 | PIN 틀림 → `door_report_fail(METHOD_BT)` → 키패드와 같은 `auth_fail()` |
| 성공도 같은 경로 | `door_remote_open()` → `auth_success()` (실패 초기화·출입 시간 확인·기록·서보) |
| 잠금 중 거부 | LOCKOUT이면 PIN을 **확인조차 하지 않고** `ERR,LOCKOUT` → 잠금 중 무차별 대입 불가 |
| 원격 열기는 관리자만 | 문 앞에 없는 사람이 여는 기능이고 SPP는 평문 전송 → 노출 범위를 관리자 PIN으로 제한. 일반 사용자 시도는 `DENY` 기록 |
| 오타로 잠기지 않게 | 명령·시각 형식 검사를 **PIN 확인보다 먼저** 수행 |

### 7-8. 안드로이드 앱 (MIT App Inventor)
```mermaid
flowchart TD
    A["ClockRx 100ms"] --> B{"connected?"}
    B -->|"no"| C["reset UI"]
    B -->|"yes"| D{"bytes available?"}
    D -->|"yes"| E["ReceiveText until LF"]
    E --> F["handleLine"]
    F --> D
    F --> G{"first field"}
    G -->|"ST"| H["status card + fail n/5 + time"]
    G -->|"L"| I["append log row"]
    G -->|"END"| J["release busy"]
    G -->|"OK"| K["notify, release busy, STATUS"]
    G -->|"ERR"| L["Korean error popup, release busy"]
```
| 기능 | 구현 |
| --- | --- |
| 줄 단위 수신 | `BluetoothClient.DelimiterByte = 10` + `ReceiveText(-1)` → LF까지 한 줄씩 |
| 자동 새로고침 | `ClockPoll` 2초마다 `$STATUS` (다른 명령 처리 중이 아닐 때만) |
| 명령 직렬화 | 전역 `busy` 플래그로 한 번에 하나만 → 보드 RX 버퍼 넘침과 응답 뒤섞임 방지 |
| 무응답 대비 | 10초 무응답 시 `busy` 해제, 기록 줄이 올 때마다 타이머 초기화 |
| 시각 동기화 | `Clock.FormatDateTime(Now, "yyMMddHHmm")` → `$TIME` |
| 권한 | 안드로이드 12+ `BLUETOOTH_CONNECT` 런타임 권한 요청 |
| 보안 | PIN을 앱에 저장하지 않음 |

**`.aia` 자동 생성:** App Inventor 블록을 손으로 배치하면 변수 종류·소켓 연결 실수가 잦아, 디자이너(`.scm` JSON)와 블록(`.bky` Blockly XML) 파일을 **PowerShell 스크립트로 생성해 zip으로 묶었습니다.** 생성 후 XML을 다시 파싱해 `if` 블록 수·빈 소켓·변수 이름 불일치를 자동 검사했습니다 (if 20개, 불일치 0, 빈 소켓 0).

### 7-9. 주변장치 드라이버
| 장치 | 기법 |
| --- | --- |
| 키패드 | 행을 하나씩 LOW로 내리고 열을 읽음. 10ms 스캔, **3회 연속 일치 시 확정**(디바운싱), 눌린 순간만 8칸 큐에 저장 |
| LCD | 목표 화면 `want[2][16]`과 실제 화면 `shown[2][16]`을 비교해 **다른 글자 1개만** 전송 → I2C가 느려도 루프가 멈추지 않음 |
| 서보 | 20ms마다 2°씩 목표로 이동 (부드러운 개폐 + 돌입 전류 완화), 부팅 1초 뒤 PWM 시작 |
| LED | 빨강 깜빡임을 `millis()`로 계산 — 추가 타이머 없음 |
| 시계 | RTC를 250ms마다만 읽고 캐시 |

---

## 8. 트러블슈팅

> 형식: **증상 → 원인 → 해결**

| # | 증상 | 원인 | 해결 |
| --- | --- | --- | --- |
| 1 | 지문 센서가 전혀 응답하지 않음 | 판매처 안내와 실제 선 색이 다름, 보드 UART1 커넥터의 TX/RX 표기가 **상대 기기 기준** | CP2102 + SFGDemo로 센서 단독 동작부터 확인 후 보드 연결. 실측 결과(빨강 VCC, 검정 GND, 노랑 TX, 흰 RX)대로 **같은 이름끼리** 연결 |
| 2 | 손가락을 오래 대면 실패가 3~4회 쌓여 금방 잠김 | 300ms마다 인증을 새로 시작 | 결과 후 손가락을 뗄 때까지 대기하는 **LIFT 상태** 추가 |
| 3 | 서보가 움직일 때 보드가 리셋됨 | 서보 돌입 전류로 5V 강하 → BOD(4.0V) 리셋 | 서보 전원을 AA 4개로 분리, GND 공통, 470µF. 펌웨어에서 20ms당 2°씩 천천히 이동 |
| 4 | 서보가 멈추지 않고 계속 회전 | 겉모양이 같은 **360° 연속회전형** MG90S | 코드가 낼 수 있는 펄스 범위(1~2ms)로는 불가능한 동작 → 하드웨어로 판단, 전원 끄고 손으로 돌려 확인 후 180°형 교체 |
| 5 | HC-06을 꽂은 채로는 굽기 실패 | ATmega128의 ISP 핀 = PE0/PE1 = USART0, HC-06 TXD가 PDI를 구동 | 굽기 전 HC-06 **TXD 선만** 분리하는 절차를 매뉴얼화 |
| 6 | USBasp로 칩 인식 불가 | 프로그래머·보드 호환 문제 | Arduino Uno를 **ArduinoISP**로 사용 (STK500v1, 19200). 시그니처 `1e9702` 확인 후에만 굽는 안전 절차 |
| 7 | 보드가 12MHz → 16MHz로 변경 | 타이머·UART·I2C 상수가 클럭 의존 | 모든 상수를 `F_CPU` 기반 매크로로 계산하도록 변경 |
| 8 | 등록된 지문 2번이 `Wrong` 처리 | 센서엔 지문 0~2가 있지만 EEPROM 사용자 테이블엔 ID 0~1만 존재 | 기본 사용자에 ID 2 추가 |
| 9 | 기본 PIN을 바꿔 구워도 반영 안 됨 | EESAVE로 EEPROM이 유지되고, 매직·버전이 같으면 초기화하지 않음 | **레이아웃 버전 2 → 3**으로 올려 첫 부팅에 한 번만 초기화 |
| 10 | ID 2의 PIN이 인증되지 않음 | ID 1과 같은 PIN → `pin_check()`가 앞 번호부터 찾음 | ID 2 = 6789로 변경, **PIN 중복 금지** 규칙 문서화 |
| 11 | 원격 열기 후 키패드 메뉴가 다시 나타남 | 메뉴가 LOCKED 복귀 시에만 닫히도록 되어 있었음 | `door_remote_open()`에서 메뉴를 먼저 닫음 |
| 12 | 앱에서 응답이 줄 단위로 안 잘림 | App Inventor 텍스트 블록의 `"\n"`이 split에서 줄바꿈으로 인식되지 않음 | 문자열 처리 대신 `DelimiterByte = 10` + `ReceiveText(-1)`로 바이트 단위 분리 |
| 13 | 기록 조회 중 응답이 섞이거나 사라짐 | `$LOG` 전송 중 2초 주기 `$STATUS`가 보드 RX 버퍼에 쌓임 | 앱에 `busy` **명령 직렬화** 도입, 10초 타임아웃 |
| 14 | 안드로이드 12+에서 기기 목록이 비어 있음 | `BLUETOOTH_CONNECT` 런타임 권한 필요 | `Screen1.Initialize`에서 권한 요청 |
| 15 | `.aia` 생성 스크립트 오동작 | PowerShell 내장 별칭(`gv`/`sv`) 충돌, 변수 대소문자 무시, 자동 변수 `$args`, zip 경로 구분자 `\` | 함수·변수 이름 변경, .NET `ZipArchive`로 경로 구분자를 `/`로 고정 |

---

## 9. 결과

| 항목 | 결과 |
| --- | --- |
| 키패드 PIN | 관리자·일반 사용자 인증, 틀리면 `Wrong! n/5` |
| 지문 | ID 0·1·2 인증, 손가락을 오래 대도 실패 1회, 센서 분리 시 `PIN only` 전환 후 자동 복구 |
| 실패 합산 · 잠금 | PIN·지문·BT 실패 합산 5회 → 30초, 이후 60초, 120초 |
| 전원 리셋 | 잠금 중 전원을 뽑았다 꽂아도 LOCKOUT으로 부팅 |
| 출입 시간 | 자정 넘김 구간 포함 동작, 시간 외 거부는 실패 횟수 미포함 |
| 블루투스 | `$STATUS` / `$OPEN` / `$LOG` / `$TIME` / `$HOURS` 터미널·앱 모두 확인 |
| 앱 | 2초 자동 새로고침, 원격 열기, 기록 10/20/50건, 폰 시각 동기화 |

### 자원 사용량 (avr-gcc `-Os`)
| 자원 | 사용 | 전체 |
| --- | --- | --- |
| Flash | 약 17.4KB | 128KB (14%) |
| SRAM (정적) | 약 1.9KB | 4KB |
| EEPROM | 4KB | 4KB (사용자 16명 + 기록 480건) |

---

## 10. 빌드 및 펌웨어 굽기

### 빌드
- Microchip Studio 7 (또는 avr-gcc)에서 모든 `.c` 파일을 하나의 프로젝트로 빌드
- Device: `ATmega128`, 최적화 `-Os`, 표준 C99, `F_CPU=16000000UL` (`config.h`에 기본 정의)
- 바로 굽기용 결과물: `doorlock_hours.hex`

### 굽기 (Arduino Uno를 ArduinoISP로 사용)
1. **HC-06의 TXD 선(→ PE0)을 뺍니다.** PE0/PE1이 ISP 핀과 같아 굽기가 실패할 수 있습니다.
2. AVRDUDESS 설정: Programmer `Atmel STK500 Version 1.x firmware`, Uno COM 포트, Baud `19200`, MCU `ATmega128`
3. **Detect** → `1e9702`가 나오는지 확인합니다. (`1e950f`는 Uno 자신이므로 절대 Program 금지)
4. Flash에 `.hex`를 넣고 **Program!**
5. 퓨즈는 건드리지 않습니다 (L=0x3F, H=0xC1, E=0xFF). EESAVE 덕분에 다시 구워도 사용자·실패 횟수·기록이 유지됩니다.
6. ISP 선을 빼고 HC-06 TXD를 다시 연결합니다.

### 설정값 (`config.h`)
| 매크로 | 기본값 | 의미 |
| --- | --- | --- |
| `DOOR_OPEN_DEG` | 90 | 열림 각도 |
| `OPEN_HOLD_MS` | 5000 | 열린 뒤 자동으로 닫힐 때까지 |
| `FAIL_LIMIT` | 5 | 잠금까지 허용 실패 횟수 |
| `PIN_MIN_LEN` / `PIN_MAX_LEN` | 4 / 8 | PIN 길이 |
| `RTC_FAIL_ALLOW` | 0 | 시각을 모를 때 시간 제한 사용자 허용 여부 (0 = 거부) |
| `LED_ACTIVE_LOW` | 0 | LED가 LOW에서 켜지는 배선이면 1 |

---

## 11. 사용 방법

### 11-1. 기본 사용자 (펌웨어 초기값, EEPROM VERSION 3)
| ID | PIN | 권한 | 지문 | 출입 시간 |
| --- | --- | --- | --- | --- |
| 0 | 4567 | 관리자 | 센서 0번 | 항상 (관리자는 제한 불가) |
| 1 | 5678 | 일반 | 센서 1번 | 기본 제한 없음 |
| 2 | 6789 | 일반 | 센서 2번 | 기본 제한 없음 |

> 시연용 기본값입니다. 실제 사용 시에는 반드시 변경해야 합니다.

### 11-2. 전원 켜기와 화면 읽기
1. 서보 건전지 → 보드 순서로 전원을 켭니다.
2. 부팅 후 3초 동안 아랫줄에 RTC 상태가 표시됩니다: `RTC OK` 정상 / `RTC NOT SET` 시각 설정 필요 / `RTC NONE` 배선 확인
3. 아랫줄이 `Enter PIN + #`이면 준비 완료, `PIN only(FP err)`이면 지문 센서 배선을 확인합니다.

| 상태 | LCD 윗줄 | LCD 아랫줄 | LED |
| --- | --- | --- | --- |
| 대기 | `12/08 19:30:05` (끝에 `?` = 시각 미설정) | `Enter PIN + #` | 꺼짐 |
| PIN 입력 중 | `Enter PIN + #` | `****` | 꺼짐 |
| 틀림 | `Enter PIN + #` | `Wrong! 2/5` | 빨강 깜빡 |
| 시간 외 거부 | `Enter PIN + #` | `Not allowed now` | 빨강 깜빡 |
| 열림 | `Welcome! ID 0` | `Open 90 deg` | 초록 |
| 닫히는 중 | `Closing...` | 각도 감소 | 꺼짐 |
| 잠금 | `LOCKED OUT` | `Wait 27s` | 빨강 계속 |

### 11-3. 키패드
```
 1  2  3  A      A = 관리자: RTC 시각 설정
 4  5  6  B      B = 관리자: 출입 기록 보기
 7  8  9  C      C = 관리자: 사용자 출입 시간 설정
 *  0  #  D      * = 한 글자 지우기, # = 확인, D = (메뉴에서) 나가기
```

**비밀번호로 열기**
1. 숫자를 누르면 `*`가 하나씩 표시됩니다 (최대 8자리).
2. `#`을 누릅니다.
   - 성공 → `Welcome! ID n`, 문 열림, 5초 뒤 자동으로 닫힘, 실패 횟수 0으로 초기화
   - 틀림 → `Wrong! n/5`
   - 4자리 미만 → `Too short` (실패로 세지 않음)

**관리자 메뉴 공통:** 문이 잠긴 대기 화면에서 `A`/`B`/`C`를 누르고 관리자 PIN(`4567#`)을 입력합니다. 관리자 PIN이 틀리면 실패 횟수가 +1 됩니다. 메뉴에서는 `D` = 나가기, `*` = 지우기, 30초 무입력 시 자동 종료되며 지문 인증은 무시됩니다.

| 메뉴 | 입력 | 예시 |
| --- | --- | --- |
| `A` 시각 설정 | `YYMMDDhhmm#` 또는 `YYMMDDhhmmss#` | 2026-12-08 19:30 → `2612081930#` |
| `B` 기록 보기 | `#`/`B` = 더 오래된 기록, `A` = 더 최근 기록 | `1:U0 BT OK` (번호:사용자 수단 결과) |
| `C` 출입 시간 | `IISSEE#` (사용자 2자리, 시작 시, 끝 시) | `010918#` → ID1은 09:00~17:59 / `012206#` → 22:00~05:59 / `019900#` → 제한 해제 |

### 11-4. 지문
- 대기 화면에서 **손가락을 센서에 올리기만** 하면 됩니다 (0.3초마다 자동 확인, 버튼 불필요).
- 결과는 비밀번호와 똑같이 표시됩니다 (`Welcome! ID 1` / `Wrong! n/5` / `Not allowed now`).
- 다시 시도하려면 **손가락을 한 번 뗐다가** 다시 올립니다.
- 문이 열려 있거나, 잠금 중이거나, 관리자 메뉴 안에서는 지문을 읽지 않습니다.
- 지문 등록·삭제는 현재 PC의 SFGDemo로 합니다 (**지문 저장 번호 = 사용자 ID**).

### 11-5. 블루투스 터미널 (Serial Bluetooth Terminal)
1. 안드로이드 설정에서 **BT04-A**(HC-06)와 페어링합니다 (PIN `1234` 또는 `0000`).
2. 앱에서 **Devices → Bluetooth Classic → BT04-A**로 연결하고, Settings → Send → Newline을 `CR+LF`로 설정합니다.
3. 명령을 대문자, 띄어쓰기 없이 입력합니다.

| 명령 | 응답 예 | 설명 |
| --- | --- | --- |
| `$STATUS` | `ST,LOCKED,0,12/08 19:30` | 상태, 실패 횟수, 현재 시각 |
| `$OPEN,4567` | `OK` | 원격 열기 (관리자, 문 잠김 상태에서만) |
| `$LOG,10,4567` | `L,1,12/08 19:30:12,0,BT,OK` … `END` | 최근 N건 기록 |
| `$TIME,2612081930,4567` | `OK` | RTC 시각 설정 |
| `$HOURS,1,4567` | `HOURS,1,ANY` | ID1 출입 시간 조회 |
| `$HOURS,1,9,18,4567` | `OK,HOURS,1,09,18` | ID1을 09:00~17:59로 설정 |
| `$HOURS,1,ANY,4567` | `OK,HOURS,1,ANY` | ID1 제한 해제 |

| 오류 응답 | 의미 |
| --- | --- |
| `ERR,PIN` | PIN 틀림 → 실패 횟수 +1 |
| `ERR,AUTH` | 맞는 PIN이지만 관리자가 아님 (횟수 증가 없음) |
| `ERR,LOCKOUT` | 잠금 중 (PIN 확인 자체를 하지 않음) |
| `ERR,BUSY` | 문이 열려 있거나 움직이는 중 |
| `ERR,TIME` | 없는 날짜이거나 RTC 응답 없음 |
| `ERR,USER` / `ERR,ADMIN` | 없는 사용자 / 관리자는 출입 시간 설정 불가 |
| `ERR,FMT` / `ERR,CMD` | 형식 오류 / 알 수 없는 명령 |

> 블루투스 모듈은 한 번에 **한 앱만** 연결할 수 있습니다. 앱을 쓸 때는 터미널 연결을 끊어 주세요.

### 11-6. 안드로이드 앱 (도어락 리모컨)
1. [MIT App Inventor](https://ai2.appinventor.mit.edu/)에서 `DoorlockApp_full.aia`를 가져와(Import) APK로 빌드하거나 AI2 Companion으로 실행합니다.
2. 앱을 실행하고 "근처 기기" 권한을 **허용**합니다.
3. **기기연결** → **BT04-A**를 선택합니다. 연결되면 상태 카드가 표시되고 2초마다 자동 갱신됩니다.

```
┌──────────────────────────────┐
│ [기기연결]  [연결 끊기]          │
│ ┌──────────────────────────┐ │
│ │          잠김             │ │  ← 회색 잠김 / 초록 열림 / 주황 닫는 중 / 빨강 잠금 차단
│ └──────────────────────────┘ │
│   실패 0/5 · 12/08 19:30       │
│ 관리자 PIN [●●●●]              │
│ [문 열기]   [상태 새로고침]      │
│ [   폰 시각으로 맞추기   ]       │
│ 기록 [10▼]  [기록 보기]         │
│ 12/08 19:30:12 관리자 블루투스 성공 │
└──────────────────────────────┘
```

| 버튼 | 동작 |
| --- | --- |
| 문 열기 | 관리자 PIN으로 원격 열기 (`$OPEN`) |
| 상태 새로고침 | 즉시 상태 갱신 (`$STATUS`) |
| 폰 시각으로 맞추기 | 폰 시계로 도어락 RTC 설정 (`$TIME`) |
| 기록 보기 | 최근 10/20/50건 조회 — 시각 · 누가 · 수단(비밀번호/지문/블루투스) · 결과(성공/실패/거부) |
| 연결 끊기 | 블루투스 해제, 화면 초기화 |

- 응답을 기다리는 동안 버튼이 잠시 비활성화되며, 10초간 응답이 없으면 "도어락 응답이 없습니다"가 표시됩니다.
- 오류는 한국어 팝업으로 안내됩니다 (예: "PIN이 틀렸습니다 (실패 횟수 +1)", "잠금 차단 중입니다").
- PIN은 앱에 저장되지 않으므로 실행할 때마다 입력합니다.

### 11-7. 실패 횟수와 잠금 규칙
| 항목 | 동작 |
| --- | --- |
| 실패로 세는 것 | 틀린 PIN(키패드 · BT · 앱), 등록되지 않은 지문, 관리자 메뉴 PIN 틀림 |
| 실패로 안 세는 것 | 4자리 미만 입력, 시간 외 거부, 일반 사용자의 원격 열기 시도, 형식 오류 |
| 5회 실패 | `LOCKED OUT` + 빨강 LED, 모든 입력 거부 |
| 잠금 시간 | 1번째 30초 → 2번째 60초 → 3번째부터 120초 |
| 초기화 | 아무 수단으로든 **인증에 한 번 성공**해야 단계가 초기화 |
| 전원 리셋 | 잠금 유지 (대기 시간은 처음부터 다시) |

---

## 12. 파일 구성

| 파일 | 설명 |
| --- | --- |
| `main.c` | 초기화, 논블로킹 슈퍼루프 |
| `config.h` | 클럭·서보·문·PIN·잠금 공통 설정 |
| `iface.h` | 파트 간 공통 인터페이스 |
| `door.c` / `door.h` | 문 상태머신, 인증, 잠금, 관리자 메뉴, UI |
| `fp.c` / `fp.h` | 지문 센서 드라이버 (인증·등록·삭제) |
| `bt.c` | 블루투스 명령 프로토콜 |
| `store.c` / `store.h` | EEPROM 사용자·실패 횟수·출입 기록 |
| `rtc.c` / `rtc.h` | DS3231M RTC, 시각 압축, 출입 시간 판단 |
| `keypad.c/h`, `lcd.c/h`, `i2c.c/h`, `servo.c/h`, `led.c/h`, `tick.c/h` | 주변장치 드라이버 |
| `stubs.c` | 개발 초기 파트 간 임시 함수 (통합 후 비어 있음) |
| `DoorlockApp_full.aia` | 안드로이드 앱 (MIT App Inventor 프로젝트, 최종) |
| `DoorlockApp.aia` | 안드로이드 앱 초기 버전 |
| `doorlock_hours.hex` | 빌드된 최종 펌웨어 |
| `README_hours.txt`, `changes.diff` | 사용자별 출입 시간 기능 추가 내역 |

---

## 13. 한계 및 개선 방향

| 한계 | 개선안 |
| --- | --- |
| HC-06(SPP)은 암호화가 없고 페어링 PIN이 고정 → 근거리 도청 가능 | BLE 모듈 + 챌린지-응답(난수 + HMAC) 인증 |
| PIN을 EEPROM에 BCD 평문으로 저장 | 솔트 + 해시 저장 |
| 지문 등록·사용자 추가·PIN 변경 UI 없음 | 이미 구현된 `fp_enroll_*` / `fp_delete_*` API를 관리자 메뉴에 연결 |
| 앱에 잠금 남은 시간 표시 없음 | `$STATUS` 응답에 남은 초 필드 추가 |
| iOS 미지원 (클래식 블루투스) | BLE로 전환 |
| 지문 센서는 300개 저장 가능하지만 16명만 사용 | 사용자 테이블 확장 |

---

## 14. 배운 점

1. **논블로킹 설계는 기능이 늘어날수록 가치가 커집니다.** 지문·블루투스·EEPROM처럼 느린 작업을 추가해도 키패드 반응성이 그대로 유지되었습니다.
2. **보안 규칙은 한 곳에서.** 원격 열기를 별도 경로로 만들지 않고 기존 `auth_success` / `auth_fail`을 재사용해 블루투스가 우회로가 되는 것을 구조적으로 막았습니다.
3. **하드웨어 디버깅은 변수를 하나씩.** 센서 단독 테스트 → 보드 연결 순서로 나누고, "코드가 낼 수 있는 출력의 범위"로 하드웨어·소프트웨어 문제를 구분했습니다.
4. **영속 데이터에는 버전 관리가 필요합니다.** EEPROM 레이아웃이나 기본값이 바뀌면 버전을 올려야 한다는 것을 EESAVE 문제로 배웠습니다.
5. **팀 코드는 기록을 남기며 고칩니다.** 변경표와 원본 보존으로 통합 충돌을 줄였습니다.
6. **도구가 불편하면 도구를 만듭니다.** 반복적인 블록 작업을 스크립트 생성 + 자동 검증으로 바꿔 실수를 없앴습니다.

---

## 15. 만든 사람

- **Oziriri** — 홍익대학교 전자전기융합공학과 · 지문 센서 드라이버, 블루투스 펌웨어, 안드로이드 앱, 통합 담당
- 임베디드 시스템 설계 텀 프로젝트 4인 팀 (2026년 2학기)

---
---

# English Summary

**A door lock on ATmega128A (16MHz) that unifies keypad PIN, fingerprint and Bluetooth authentication under a single security policy.**

This is a 4-person embedded systems term project at Hongik University (Fall 2026). I was responsible for the **fingerprint sensor driver (`fp.c`)**, the **Bluetooth firmware (`bt.c`)**, the **Android app**, and cross-module integration.

### Highlights
- **One security path for every method:** PIN, fingerprint and Bluetooth all go through the same `auth_success()` / `auth_fail()`, so Bluetooth can never become a bypass.
- **Shared failure counter with progressive lockout:** 5 failures from any combination of methods → lockout of 30 s, then 60 s, then 120 s.
- **Power-cycle resistant:** the failure count and lockout level are written to EEPROM with priority and restored at boot, so unplugging the board does not reset the lockout (fail-secure on corrupted values).
- **Per-user access hours** using a DS3231M RTC, including windows that cross midnight. Out-of-hours denials are logged but not counted as failures.
- **480-entry access log** in an EEPROM ring buffer with power-loss-safe write ordering (invalidate sequence → write data → write sequence last) and a non-blocking 64-slot write queue.
- **Fully non-blocking super-loop:** UARTs are interrupt-driven ring buffers, the fingerprint driver is an asynchronous state machine with a 9-stage byte parser, and the LCD sends only one changed character per loop.
- **Bluetooth text protocol** (`$OPEN`, `$STATUS`, `$LOG`, `$TIME`, `$HOURS`) with TX flow control and streaming of up to ~15 KB of logs at 9600 bps without stalling the main loop.
- **Android app** (MIT App Inventor) with live status polling, remote open, log viewer and phone-to-RTC time sync. The `.aia` project was generated and validated by a PowerShell script.

### Tech Stack
C99 (avr-gcc), ATmega128A, Microchip Studio 7, AVRDUDESS + ArduinoISP, JM-101B fingerprint sensor, HC-06 Bluetooth, DS3231M RTC, I2C LCD 1602, 4x4 keypad, MG90S servo, MIT App Inventor.

### Results
All features verified on real hardware. Flash 17.4 KB / 128 KB, SRAM ~1.9 KB / 4 KB, EEPROM fully used (16 users + 480 log entries).

### Usage (quick)
- **Keypad:** enter PIN + `#`. Admin menus: `A` set time, `B` view log, `C` set user access hours.
- **Fingerprint:** place a finger on the sensor while the door is locked; lift and re-place to retry.
- **Bluetooth terminal:** pair with `BT04-A`, send e.g. `$STATUS`, `$OPEN,<admin PIN>`, `$LOG,10,<admin PIN>`.
- **App:** import `DoorlockApp_full.aia` into MIT App Inventor, connect to `BT04-A`, enter the admin PIN to open the door or view logs.
