사용자별 출입 시간 설정 추가 (12-08 파일 세트 기준)

바뀐 파일: door.c, bt.c  (나머지 파일은 12-08 세트 그대로)
바뀐 내용: changes.diff
바로 굽기: doorlock_hours.hex  (굽기 전 HC-06 TXD 선(→PE0) 빼기)

[키패드] C → 관리자 PIN # → IISSEE #
  010918#  1번은 09:00~17:59만
  022206#  2번은 22:00~05:59만 (자정 넘김)
  019900#  1번 제한 없음 (SS = 99)
  번호 2자리를 누르면 윗줄에 지금 설정 표시. 저장 후에도 메뉴에 남음.
  D 또는 * = 나가기, 30초 무입력이면 자동으로 나감

[블루투스]
  $HOURS,1,9,18,4567   설정   → OK,HOURS,1,09,18
  $HOURS,1,ANY,4567    해제   → OK,HOURS,1,ANY
  $HOURS,1,4567        조회   → HOURS,1,09,18
  오류: ERR,USER(없는 사용자) / ERR,ADMIN(관리자는 항상 허용) / ERR,FMT / ERR,PIN / ERR,AUTH / ERR,LOCKOUT

[주의]
  시각을 먼저 맞춰야 함 (A 메뉴 또는 $TIME).
  시각을 모르면(RTC NOT SET) 시간 제한이 있는 사용자는 거부됨 (RTC_FAIL_ALLOW 0).
  C 키는 원래 파트 F용으로 비워 둔 키. 필요하면 door.c handle_key의 'C' 한 줄만 바꾸면 됨.

[같이 고친 것]
  블루투스 $OPEN으로 열릴 때 키패드 메뉴가 열려 있었으면 문이 닫힌 뒤 메뉴가 다시 나타나던 버그
  블루투스 PIN 실패로 LOCKOUT이 될 때 키패드 메뉴 닫기
