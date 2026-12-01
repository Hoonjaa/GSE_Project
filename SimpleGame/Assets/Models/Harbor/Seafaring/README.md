# 선박과 섬 지형

## 플레이어 첫 배

- `Harbor_PlayerShip.blend`에는 편집용 메시, 항해 미리보기, 갑판 확인 장면이 있습니다. `Ships/SHP_Player_StarterSloop.glb`에는 청록 선체와 아이보리 돛을 갖춘 8m 플레이어 소형 돛단배가 들어 있습니다.
- 선체, 갑판, 선실, 갑판 부속, 타륜 받침과 타륜, 돛대, 밧줄, 주돛, 앞돛, 깃발을 11개 메시로 나눴습니다. 타륜 `SHP_Player_HelmWheel`에는 회전축 중심 피벗이 있습니다.
- 선박 원점은 선체 중심 수면입니다. 갑판 높이는 기존 `ShipDeck` 규격인 약 1.247m입니다. 타륜과 조종 자리, 승하선, 낚시, 동료 배치 기준점은 GLB 노드이며 `SeafaringCatalog.json`의 `playerShip`에 좌표가 들어 있습니다. 갑판 확인 장면에서 녹색은 승하선, 파란색은 낚시, 황동색은 조종 자리입니다.
- [항해 미리보기](Preview/Player_StarterSloop.png)와 [갑판 미리보기](Preview/Player_StarterSloop_Deck.png)를 볼 수 있습니다.

## 해적 조우

- `Harbor_Pirates.blend`의 `02 Pirate Cutter`, `03 Pirate Crew`, `04 Boarding Deck` 장면에서 선박·선원·갑판을 확인할 수 있습니다. `01 Pirate Asset Sources`에는 기준 원점에 맞춘 편집용 메시가 있습니다.
- `Pirates/SHP_Pirate_Cutter.glb`는 선체, 갑판, 선실, 난간, 돛대, 밧줄, 돛, 깃발을 각각 이름 붙인 7.5m 해적선입니다. 선체의 원점은 수면 높이이며, 보행 갑판 높이는 현재 조우의 기준인 1.05m입니다. 양옆 승선 자리와 선원·상자 위치는 이름 붙인 GLB 노드로 들어 있습니다.
- `Pirates/PIR_Crew_Animated.glb`에는 붉은 두건을 쓴 해적 2명의 프리셋과 공용 골격이 있습니다. `SeafaringCatalog.json`의 `pirates.crew.presets`에 파츠별 인덱스와 메시 이름이 들어 있습니다. 두 해적은 장화 메시를 공유하며, 대기·걷기·달리기·점프·좌우 90도 회전을 사용할 수 있습니다.
- `Pirates/GEAR_Pirate_Cutlass.glb`는 해적 오른손의 `Socket_Grip_R`에 붙이는 소품입니다. 손잡이 중심이 원점입니다. `Pirates/PRP_Pirate_LootChest.glb`의 원점은 상자 바닥입니다. 갑판 배치 기준은 `MRK_Pirate_LootChest`에 들어 있습니다.

## 섬

- `Harbor_Islands.blend`의 `02 Island Atlas`에는 원형, 초승달형, U자형, 아령형, 불규칙형, 물방울형, 분열형, 암초군형을 모아 두었습니다. `03 Starting Island Harbor`에는 기존 항구 건물과 나무 등을 조합한 80m 시작섬 배치 예시가 있습니다.
- `Islands/ISL_*.glb`는 섬 유형별로 건조 지형 `_Terrain`, 얕은 해저 `_Shoals`, 항구 후보 위치 `_Harbor_Marker`를 담고 있습니다. 지형과 얕은 해저는 수면 높이에서 접합니다. 분열형은 물길로 나뉜 육지 2개, 암초군형은 작은 섬 7개로 구성됩니다.
- `SeafaringCatalog.json`의 `islands.shapes`에 기존 `IslandShape` 순서, 해안 최대 폭, 최대 고도와 항구 후보 좌표가 들어 있습니다. 높이와 항구 후보는 이번 모델에 맞춘 아트 기준입니다. 아틀라스는 해안선 비교를 위해 표시 폭을 맞추고, 시작섬 장면은 미터 단위 크기로 배치했습니다.

좌표는 미터 단위입니다. Blender에서는 위 `+Z`와 정면 `-Y`, GLB에서는 위 `+Y`와 정면 `+Z`입니다. 색은 `COLOR_0` 버텍스 속성에 있습니다. 바닷물과 지물 배치는 미리보기 장면에서 확인할 수 있습니다.
