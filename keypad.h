#ifndef KEYPAD_H
#define KEYPAD_H
void keypad_init(void);
void keypad_task(void);      /* 메인 루프: 10ms마다 스캔 */
char keypad_get(void);       /* 새로 눌린 키 ('0'~'9','A'~'D','*','#'), 없으면 0 */
#endif
