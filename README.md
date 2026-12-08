# ATmega128 지문 · 블루투스 도어락

ATmega128A(16MHz) 기반 도어락 펌웨어입니다. **비밀번호(키패드) · 지문 · 스마트폰 블루투스** 세 가지 인증 방식을 하나의 보안 규칙으로 묶었습니다.
임베디드 시스템 설계 텀 프로젝트 (2026년 2학기, 4인 팀).

## 주요 기능
- **4가지 열기 방법**: 키패드 PIN, 지문(JM-101B), 블루투스 터미널 `$OPEN`, 안드로이드 앱(MIT App Inventor)
- **통합 보안 규칙**: PIN·지문·블루투스 실패를 합산해 5회 실패 시 잠금(30초 → 60초 → 120초), 전원을 껐다 켜도 잠금 유지(EEPROM)
- **사용자별 출입 시간**: 자정 넘김 구간 포함, RTC(DS3231M) 기준으로 판단
- **출입 기록**: 시각·사용자·수단·결과를 EEPROM에 최대 480건 저장, LCD 메뉴/블루투스로 조회
- **관리자 메뉴**(키패드 A/B/C): RTC 시각 설정, 기록 보기, 출입 시간 설정
- **논블로킹 슈퍼루프**: 모든 task가 기다리지 않고 바로 리턴 → 지문 인식·기록 전송 중에도 키패드·LCD·서보 정상 동작

## 하드웨어
| 장치 | 연결 |
| --- | --- |
| 지문 센서 JM-101B (AS608 호환) | USART1, 57600bps |
| 블루투스 HC-06 호환 | USART0 (PE0/PE1), 9600bps |
| LCD 1602 (I2C) + RTC DS3231M | I2C (PD0 SCL, PD1 SDA) |
| 4x4 키패드 | PORTC |
| 서보 MG90S | PB5 (Timer PWM) |
| LED | PA0 초록, PA1 빨강 |

## 파일 구성
| 파일 | 역할 |
| --- | --- |
| `main.c` | 메인 슈퍼루프 |
| `door.c/h` | 문 상태머신, 인증 처리, 잠금, 관리자 메뉴, LCD/LED UI |
| `fp.c/h` | 지문 센서 패킷 드라이버 및 인증 상태머신 |
| `bt.c` | 블루투스 텍스트 명령 프로토콜 (`$OPEN`, `$STATUS`, `$LOG`, `$TIME`, `$HOURS`) |
| `store.c/h` | EEPROM 사용자·실패 횟수·출입 기록 저장 |
| `rtc.c/h` | DS3231M RTC, 출입 시간 판단 |
| `keypad`, `lcd`, `i2c`, `servo`, `led`, `tick` | 주변장치 드라이버 |
| `config.h`, `iface.h` | 공통 설정, 파트 간 인터페이스 |
| `DoorlockApp_full.aia` | 안드로이드 앱 (MIT App Inventor 프로젝트) |
| `doorlock_hours.hex` | 빌드된 펌웨어 |
| `README_hours.txt`, `changes.diff` | 출입 시간 기능 추가 내역 |

## 빌드
avr-gcc (C99, `-Os`) / Microchip Studio 7, MCU `atmega128`, `F_CPU=16000000UL`.
굽기 전 HC-06 TXD 선(PE0)을 분리하세요 (ISP 핀과 공유).
