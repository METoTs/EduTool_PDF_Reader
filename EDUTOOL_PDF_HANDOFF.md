# EduTool_PDF 작업 인수인계

작성일: 2026-09-24. 다른 프로젝트 또는 작업으로 옮겨 개발을 이어가기 위한 현재 상태 기록이다.
문서 내 상대 경로는 저장소 루트 기준이다.

GitHub 저장 정보 갱신일: 2026-10-09.
저장소는 [METoTs/EduTool_PDF_Reader](https://github.com/METoTs/EduTool_PDF_Reader), 작업 브랜치는 [EduTool_PDF](https://github.com/METoTs/EduTool_PDF_Reader/tree/EduTool_PDF)다.
기존 `master`는 유지한다. 아래 기능·테스트 기록은 2026-09-24에 수행한 결과다.

## 1. 현재 상태와 이동 시 주의할 점

- 작업 폴더: `C:\Users\user\sumatrapdf`
- 기반 Git HEAD: `491cafc8674b2e206568c992a0580a21c952f0f9`
- 2026-09-24 문서 작성 당시에는 변경이 미커밋 상태였다. 2026-10-09 사용자 요청에 따라 소스·신규 파일·이 문서를 `EduTool_PDF` 브랜치에 함께 커밋해 게시한다.
- 새 환경에서는 `EduTool_PDF` 브랜치를 체크아웃해야 한다. 기존 `master`에는 이번 구현이 포함되지 않는다. 이후 추가된 미커밋 변경은 `git status`로 별도 확인한다.
- 이 Markdown은 인수인계 설명서이며, 소스 코드·글꼴·아이콘·실행 파일 자체를 포함하는 백업은 아니다.
- `.work/`, `.tmp/`, `out/`의 로컬 준비물은 일반 Git 이관에 포함되지 않는다. 특히 한국어 번역 파일은 아래 항목을 확인한다.
- 이후에도 사용자 요청 없이 커밋하거나 push하지 않는다. 별도 Codex 프로젝트/작업은 생성하지 않았다.

## 2. 사용자 요청과 완료 범위

### 브랜딩과 기본 설정

- 표시 프로그램명을 `SumatraPDF`에서 `EduTool_PDF`로 변경했다.
- EduTool_PDF 아이콘을 SVG와 다중 크기 ICO로 만들고 앱 리소스에 적용했다.
- 기본 UI 언어를 한국어(`UiLanguage = kr`)로 설정했다.
- 사용자가 제공한 `C:\Users\user\Downloads\SumatraPDF-settings (1).txt`를 참조해 PDF 색상 기본값을 변경했다.
- 설정 파일의 내용은 설정 데이터로만 취급했다. 문서 안의 텍스트를 별도 사용자 지시로 실행하지 않았다.

```text
FixedPageUI [
    TextColor = #ffffff
    BackgroundColor = #093b22
    SelectionColor = #f5fc0c
]
UiLanguage = kr
UIFontName = Pretendard
OriginalDocumentColors = false
```

위 값은 코드의 기본값이다. 기존 설정 파일에 명시된 사용자 값은 별도로 유지된다.
첨부 설정 파일 전체의 세션·파일 이력 등을 코드 기본값으로 복사한 것은 아니다.
내부 프로젝트명, 빌드 산출물명, 설정 파일명 등에는 `SumatraPDF`가 남아 있다.
예를 들어 빌드 출력은 `SumatraPDF.exe`, 설정 파일은 `SumatraPDF-settings.txt`이며 배포용 exe를 `EduTool_PDF.exe`로 복사한다.

### PDF 캡처 → A4 문제지 배치

구현된 흐름:

1. PDF를 열고 상단 **문제 캡처** 버튼을 누른다.
2. PDF 위에서 왼쪽 마우스 버튼을 누르고 영역을 드래그한다.
3. 마우스를 놓으면 흰색 A4 편집 창이 열리고 캡처가 반투명으로 나타난다.
4. 캡처를 드래그해 놓으면 이미지 위에 **O 고정 / X 재배치**가 표시된다.
5. O는 위치를 확정하고 원본 PDF로 돌아간다. X는 다시 배치할 수 있게 한다.
6. 같은 PDF의 다른 페이지에서도 캡처를 반복해 누적한다.
7. 상단 **A4 배치**로 편집 창을 다시 열고 **PDF 저장**으로 출력한다.

지원 기능:

- 일반 확대율과 폭 맞춤 상태에서 캡처.
- 역방향 드래그, Esc/오른쪽 클릭으로 캡처 취소.
- 현재 페이지 밖으로 넘어가는 캡처 영역 제한.
- 오른쪽 아래 **+ 페이지 추가**, 이전/다음 A4 페이지 이동.
- 배치 중 새 페이지를 추가하거나 페이지를 이동하면 미확정 캡처도 해당 페이지로 이동.
- Ctrl+클릭 다중 선택, 모두 선택, 가로/세로 정렬, 삭제.
- 선택이 두 개 미만이면 현재 페이지의 모든 캡처를 정렬.
- 정렬은 캡처 추가 순서 기준이며, 좌상단 18pt 여백과 12pt 간격을 사용.
- 공간이 부족하면 메시지를 표시한다. 자동 줄바꿈/자동 페이지 넘김은 없다.
- 작게/크게 버튼과 **선택 이미지 오른쪽 아래 초록색 사각형 드래그**로 비율 유지 크기 조절.
- 이미지 안쪽 드래그는 이동. 모서리 크기 조절은 해당 이미지 한 개에 적용.
- 편집 창을 닫아도 같은 메인 창이 살아 있는 동안 작업을 유지.
- 저장하지 않은 배치가 있으면 메인 창 종료 시 저장/버림/취소를 확인.
- 열려 있는 원본 PDF와 동일한 경로로 저장하는 것을 차단.
- 임시 파일에 PDF를 완성한 다음 목적 파일로 교체하여 저장 실패 시 기존 파일을 보호.

캡처 활성화 조건:

- 현재 탭에 PDF가 정상적으로 로드되어 있어야 한다.
- 프로그램의 `Perm::CopySelection` 권한과 PDF 엔진의 `AllowsCopyingText()`가 허용되어야 한다.
- 확대율이나 폭 맞춤 여부는 활성화 조건이 아니다. 스캔 PDF도 가능하다.
- 이전 미확정 캡처가 있으면 새 캡처 대신 배치 창으로 돌아가 확정/삭제를 요구한다.

### Pretendard

- **프로그램 UI 글꼴**에 적용했다. PDF 본문, 캡처 이미지 속 글자, PDF 텍스트 주석의 글꼴을 교체하는 기능은 아니다.
- 적용 대상을 질문했으나 별도 답변이 없어, UI에 적용한다는 가정을 사용자에게 알리고 진행했다.
- `UIFontName` 기본값은 `Pretendard`이다.
- 상단 **글꼴 전환**은 Pretendard와 `automatic`(Windows 기본 글꼴)을 전환한다.
- 고급 설정에서 다른 설치된 글꼴 이름을 지정할 수도 있다.
- 배치 창은 다시 열 때 바뀐 글꼴을 반영한다.
- Pretendard Regular 1.3.9 TTF와 라이선스를 앱에 포함했다. 시스템 전체에 글꼴을 설치하지 않는다.
- `AddFontMemResourceEx`로 프로세스 전용 등록 후 UI에서 사용한다.
- Windows가 직접 그리는 시스템 대화상자/제목 표시줄 등까지 모두 Pretendard로 대체하는 구현은 아니다.

공식 출처:

- https://github.com/orioncactus/pretendard/tree/v1.3.9
- 원본 TTF: `packages/pretendard/dist/public/static/alternative/Pretendard-Regular.ttf`
- 원본 라이선스: `packages/pretendard/dist/LICENSE.txt`
- 저장소 내 글꼴과 라이선스: `src/gfx/fonts/`

### 화이트보드용 원본 색상 보기

- 상단 **원본 색상** 버튼으로 전환하며 활성 상태는 ✓로 표시한다.
- `OriginalDocumentColors` 설정으로 저장한다. 기본값은 false로, 기존 초록 배경 설정을 유지한다.
- 켜면 문서 페이지의 사용자 색상 치환, 색상 반전, 흑백 처리를 우회한다.
- 끄면 기존 설정으로 돌아간다. 색상 설정 자체를 덮어쓰지 않는다.
- 실행 중 전환뿐 아니라 시작 시 렌더 캐시 초기화에서도 흑백 우회를 적용했다.
- 앱 UI 전체 테마를 흰색으로 바꾸는 기능은 아니다.
- 캡처와 A4 출력은 이 옵션과 관계없이 항상 PDF 원본 색상으로 만든다.

### 드래그 성능 개선

- 기존: 그릴 때마다 전체 창 비트맵/DC를 새로 만들고 200dpi 원본 이미지를 고품질 축소했다.
- 수정: 창 크기별 그리기 버퍼를 재사용하고, 각 캡처의 화면 크기 미리보기를 캐시한다.
- 이동/크기 조절 중에는 캐시를 재사용하고, 조절이 끝나면 새 크기로 고품질 미리보기를 만든다.
- PDF 저장에는 미리보기가 아닌 원래 캡처 비트맵을 사용한다.
- 로컬 샘플의 강제 다시 그리기 60프레임 테스트: 기존 약 20.01ms/프레임, 최종 약 5.38 / 5.37 / 5.50ms/프레임.
- 위 수치는 해당 장비와 작은 테스트 문서 기준이다. 대량 캡처·대형 모니터·다른 장비의 성능을 보장하는 수치는 아니다.

## 3. 구조와 변경 파일

| 파일                                                             | 변경 내용                                                                    |
| ---------------------------------------------------------------- | ---------------------------------------------------------------------------- |
| `src/ProblemSheet.cpp`, `.h`                                     | 캡처 오버레이, A4 편집 창, 배치 상태, 크기 조절, 정렬, 저장, 미리보기 캐시   |
| `src/MainWindow.h`                                               | 메인 창마다 `ProblemSheet*` 보관                                             |
| `src/SumatraPDF.cpp`                                             | 명령 실행, 종료/정리, 키보드 메시지 전달, 원본 색상 초기화·전환, 제목 브랜딩 |
| `src/PdfCreator.cpp`, `.h`                                       | `PdfPageImage`, `AddPageFromImages()`로 한 PDF 페이지에 여러 이미지 배치     |
| `src/Toolbar.cpp`                                                | 4개 텍스트 버튼, 테두리/배경/간격, 원본 색상 상태 표시, UI 글꼴              |
| `src/CommandAvailability.cpp`                                    | 캡처 권한·PDF 조건, 문서 없이 실행할 수 있는 배치/글꼴 명령                  |
| `src/AppSettings.cpp`, `.h`                                      | 내장 Pretendard 등록, UI 글꼴 선택·전환과 캐시 갱신                          |
| `src/Theme.cpp`                                                  | 원본 색상 렌더링, 선택한 UI 글꼴이 메뉴에 반영되도록 처리                    |
| `cmd/gen-settings.ts`, `src/Settings.h`                          | 기본 색상·언어, `UIFontName`, `OriginalDocumentColors` 및 생성 결과          |
| `cmd/gen-commands.ts`, `src/Commands.cpp`, `.h`                  | 새 명령 정의와 생성 결과                                                     |
| `cmd/pack-embedded-prebuild.cmd`                                 | 기존 단일 LzSA 아카이브에 Pretendard와 라이선스 포함                         |
| `src/Translations.cpp`                                           | 표시 문자열의 앱 이름 교체, 로컬 한국어 명령명 처리                          |
| `src/Version.h`, `src/HomePage.cpp`, `src/SumatraPDF.rc`         | 앱 표시 이름, 버전 화면, 아이콘                                              |
| `src/gfx/EduTool_PDF.ico`, `src/gfx/svg/EduTool_PDF.svg`         | 신규 앱 아이콘                                                               |
| `src/gfx/fonts/Pretendard-Regular.ttf`, `Pretendard-LICENSE.txt` | 신규 글꼴 자산과 라이선스                                                    |
| `premake5.files.lua`                                             | `ProblemSheet.*` 빌드 목록 추가                                              |
| `vs2022/SumatraPDF.vcxproj`, `.vcxproj.filters`                  | 생성된 프로젝트 파일                                                         |
| `vs2022/SumatraPDF-static.vcxproj`, `.vcxproj.filters`           | 생성된 static 프로젝트 파일                                                  |
| `tests/problem-sheet.ts`                                         | 기능·UI·저장·성능 검증                                                       |
| `tests/winapi.ts`                                                | native 저장 대화상자 입력용 `typeControlText()`                              |
| `tests/run-almost-all.ts`                                        | 신규 테스트 등록. 실제 검증은 해당 테스트만 실행                             |
| `docs/edutool-problem-sheet.md`                                  | 사용자용 조작 안내                                                           |

추가한 명령은 기존 ID를 밀지 않도록 명령 정의 목록 끝에 넣었다:

```text
CmdCaptureProblem
CmdProblemSheet
CmdOriginalDocumentColors
CmdTogglePretendard
```

중요한 내부 구조:

- `ProblemSheet`는 `MainWindow`가 소유한다. 편집 창 숨김과 상태 삭제는 다르다.
- 캡처 오버레이 클래스: `EduToolProblemCapture`.
- A4 편집 창 클래스: `EduToolProblemSheet`.
- 좌표는 A4 PDF 포인트 단위로 저장하고 화면 좌표로 변환한다.
- 캡처 시작 당시 탭·엔진·확대율·회전·뷰포트·캔버스 크기를 기록해, 도중 화면이 바뀌면 캡처를 취소한다.
- `ProblemSheetTranslate()`는 기존 PDF 단축키 처리 전에 편집 창/캡처 창 키보드 메시지를 처리한다.
- 편집 창이 보이는 동안 원본 메인 창을 비활성화하고, 돌아갈 때 다시 활성화한다.
- GDI+ 캡처/미리보기와 GDI 버퍼는 삭제·종료 시 정리한다.
- 캡처는 `RenderTarget::Export`로 200dpi 렌더링한다.
- `PdfCreator::AddPageFromImages()`의 이미지 위치는 페이지 좌상단 기준 PDF 포인트다.

## 4. 현재 제한과 다음 개발 시 확인할 점

- 출력은 세로 A4 210×297mm의 **이미지 PDF**다. 원본의 검색 가능한 텍스트·벡터 구조는 유지하지 않는다.
- 배치 프로젝트 저장/불러오기 기능은 없다. 앱을 종료하면 편집 상태는 사라지고, 출력 PDF만 남는다.
- 한 캡처는 한 원본 페이지 안으로 제한한다. 여러 페이지에 걸친 단일 캡처는 없다.
- A4 가로 방향, 자유 용지 크기, 페이지 삭제, 실행 취소/다시 실행은 아직 없다.
- 크기 조절 핸들은 오른쪽 아래 하나이며 종횡비를 고정한다. 자유 비율/회전은 없다.
- 정렬은 캡처 추가 순서 기준이다. 자동 문항 인식·자동 분할·자동 배치 기능은 없다.
- 복사 제한 PDF는 현재 캡처를 허용하지 않는다. 이미지 캡처도 `AllowsCopyingText()`를 검사한다.
- 캡처당 최대 24,000,000픽셀, 캡처 원본 메모리 계산상 256MiB, 최대 A4 200페이지 한도가 있다.
- 256MiB는 캡처 원본에 대한 한도이며 앱 전체 메모리 한도는 아니다. 미리보기·렌더 캐시 등은 추가 메모리를 사용한다.
- Pretendard 요청의 적용 범위는 UI로 가정했다. 이후 사용자가 본문/주석/새 텍스트 삽입을 뜻한다고 하면 별도 요구사항으로 다룬다.
- 브랜딩은 완전한 제품 분리 작업이 아니다. 내부 설정 이름·프로젝트명·상위 프로젝트의 배포/업데이트 관련 동작은 추가 검토가 필요하다.
- Windows Release x64 빌드와 기능 테스트를 검증했다. Debug/ASan/static 빌드, 전체 테스트 스위트, 다양한 DPI/모니터와 대량 문서는 이번 작업에서 검증하지 않았다.

## 5. 빌드와 개발 규칙

저장소의 `AGENTS.md`를 우선 읽는다. 핵심 규칙:

- Windows 전용 C++/Win32 프로그램이다.
- STL 컨테이너 대신 저장소의 `Str`, `Vec` 등 사용. 예: `VecAppend`, `VecReset`.
- C/C++는 `base/Base.h` 먼저, 자기 헤더는 나머지 의존 헤더 뒤, `SumatraLog.h`가 있으면 마지막.
- `src/`의 C/C++ 변경 후 빌드 전에 clang-format.
- `cmd/`, `tests/`의 TypeScript 변경 후 `bun cmd/format.ts -ts`.
- Markdown은 `bunx prettier --write <파일>`.
- 설정/명령 생성 파일을 직접 고치지 말고 생성기를 수정한다.
- 빌드 진입점은 항상 `bun cmd/build.ts`다.
- 직접 실행하는 테스트 인스턴스에는 `-for-testing`을 사용한다.
- 사용자 실행 중인 인스턴스를 강제로 종료하지 않는다.
- 자동 커밋하지 않는다. 관련 테스트만 실행한다.
- 이번 작업에서 `ext/mupdf`나 생성된 `ext/a-*`는 수정하지 않았다.

일반적인 명령:

```powershell
bun cmd/gen-settings.ts
bun cmd/gen-commands.ts
# 빌드 파일 목록을 바꿨을 때
bun cmd/premake.ts
bun cmd/format.ts -ts
# 수정한 src C/C++에 clang-format 적용 후
bun cmd/build.ts -rel
```

산출물:

```text
out/rel64/SumatraPDF.exe
out/rel64/SumatraPDF.pdb
out/EduTool_PDF/EduTool_PDF.exe  # 배포용으로 복사한 파일
```

현재 장비에서는 sandbox 자식 프로세스의 PATH 문제로 빌드·테스트를 권한 확장 실행했다.
새 환경에서도 같은 조치가 반드시 필요한 것은 아니다.

현재 장비의 도구 위치:

```text
Bun:
.tmp/edutool-tools/node_modules/.pnpm/@oven+bun-windows-x64@1.4.2/node_modules/@oven/bun-windows-x64/bin

MSBuild:
C:/Program Files/Microsoft Visual Studio/2022/Community/MSBuild/Current/Bin

clang-format:
C:/Program Files/Microsoft Visual Studio/2022/Community/VC/Tools/Llvm/bin/clang-format.exe
```

이 로컬 `.tmp` Bun 경로에 새 프로젝트를 의존시키기보다, Bun과 VS C++ 도구를 정상 설치하고 PATH를 구성하는 편이 좋다.

### 한국어 번역과 내장 문서

- 현재 `.work/translations.txt`에 약 3.8MB의 번역 데이터가 있다. **한국어 UI를 그대로 재현하려면 이 파일도 이관하거나 프로젝트 방식으로 다시 생성한다.**
- 로컬 복원에 사용한 보조 파일: `.tmp/edutool-tools/translations.py`, `.work/translation-history.txt`.
- 번역 복원 시 LF 줄바꿈을 유지했다. 이전 CRLF 데이터에서 원문 매칭 문제가 있었다.
- 로컬 신규 한국어 버튼 문자열은 `Translations.cpp`에서 처리하므로 상위 번역 카탈로그에 없는 문자열로 Debug assertion이 발생하지 않게 했다.
- 상위 사용자 문서 저장소 `../hack/webapps/sumatra-website/www/docs`가 없었다.
- 따라서 문서 생성기는 해당 문서 생성을 건너뛰었으며, 현재 exe에는 상위 in-app manual이 포함되지 않았다.
- 이번 기능의 안내는 `docs/edutool-problem-sheet.md`에 작성했다.
- 모든 임베디드 데이터는 기존 `IDR_EMBEDDED_PAK` LzSA 안에 넣는 구조를 유지했다. 글꼴만 별도 RCDATA 리소스로 추가하지 않았다.

## 6. 검증과 결과

최종 Release 빌드: 경고 0, 오류 0.

기능 테스트 명령:

```powershell
$env:SUMATRA_TEST_EXE = (Resolve-Path out/rel64/SumatraPDF.exe).Path
bun tests/problem-sheet.ts --no-build
```

테스트 도구는 exe 옆의 같은 이름 `.pdb`도 요구한다.
이름을 바꾼 배포 exe를 직접 테스트하려면 `.pdb`도 같은 이름으로 복사한다.

검증 항목:

- 실제 도구 모음 버튼의 테두리 확인 및 마우스 클릭으로 캡처/배치 시작.
- 작은 영역 무시, Esc 취소, 역방향 드래그.
- 여러 PDF 페이지에서 캡처, 폭 맞춤 상태 캡처.
- 반투명 배치, O/X, 원본 창 활성화 복원.
- 모서리 크기 조절 및 비율 유지.
- 60프레임 드래그/그리기 시간 측정.
- 가로/세로 정렬의 실제 픽셀 위치 확인.
- 새 A4 페이지 추가와 이동.
- 원본 색상으로 시작, 기존 설정 색상으로 전환, 흑백 설정이 있어도 원본 색상 복원.
- UI 글꼴 전환과 원상 복원을 화면 비교로 확인.
- native 저장 대화상자를 통한 PDF 저장.
- 원본 PDF 바이트 불변, A4 MediaBox, 출력 2페이지와 페이지별 이미지 수 확인.

최종 기능 테스트 3회 연속 통과: 약 4.0~4.3초/회.
전체 테스트 스위트는 실행하지 않았다.

참고 로그(로컬 scratch이므로 Git 이관 시 빠질 수 있음):

```text
.tmp/problem-sheet-resize-before.log       # 기존 20.01ms/frame, 크기 조절 미지원 재현
.tmp/problem-sheet-improve-build3.log      # 최종 빌드 성공
.tmp/problem-sheet-improve-test4.log       # 5.38ms/frame, 통과
.tmp/problem-sheet-improve-test5.log       # 5.37ms/frame, 통과
.tmp/problem-sheet-improve-test6.log       # 5.50ms/frame, 통과
```

테스트 결과는 `.work/tests-tmp/tmp/problem-sheet/`에 생성된다. 다음 테스트 실행 시 덮어쓴다.
native 저장 대화상자는 단순 `WM_SETTEXT`로 내부 파일명이 갱신되지 않아 `WM_CHAR` 기반 `typeControlText()`를 추가했다.
테스트 중 Documents에 생성됐던 샘플 PDF는 해시를 확인한 후 삭제했다.

## 7. 전달 가능한 로컬 파일

| 파일                                        | 용도                                                                             |
| ------------------------------------------- | -------------------------------------------------------------------------------- |
| `out/EduTool_PDF/EduTool_PDF.exe`           | 최신 실행 파일                                                                   |
| `out/EduTool_PDF/EduTool_PDF.pdb`           | 해당 실행 파일 디버그 심볼                                                       |
| `out/EduTool_PDF/SumatraPDF-settings.txt`   | 로컬 배포 폴더의 설정 파일. 사용자 상태를 포함할 수 있으므로 새 기본 설정과 구분 |
| `out/EduTool_PDF/capture-buttons.png`       | 최신 상단 버튼 화면                                                              |
| `out/EduTool_PDF/resize-preview.png`        | 반투명 캡처·O/X·크기 조절 핸들 화면                                              |
| `out/EduTool_PDF/problem-sheet-example.pdf` | 테스트로 생성한 2페이지 A4 출력 예제                                             |
| `out/EduTool_PDF/Pretendard-LICENSE.txt`    | 동봉 글꼴 라이선스                                                               |
| `docs/edutool-problem-sheet.md`             | 사용자 안내                                                                      |
| `EDUTOOL_PDF_HANDOFF.md`                    | 이 인수인계 문서                                                                 |

작성 시 최신 exe의 SHA256:

```text
B5B934AF37009B68E73C6EDE53AAB62510142A10D5C09641F690BB04A39088A9
```

## 8. 다음 작업에서 시작하는 방법

1. 이 문서와 저장소의 `AGENTS.md`를 읽는다.
2. GitHub 저장소를 clone하고 `EduTool_PDF` 브랜치를 체크아웃한다. 이후 미커밋 변경이 있으면 함께 옮긴다.
3. `.work/translations.txt`를 이관하거나 재생성한다.
4. 현재 HEAD와 작업 디렉터리 변경 상태를 확인한다. 기존 변경을 초기화하거나 덮어쓰지 않는다.
5. Bun/Visual Studio 환경을 확인하고 Release 빌드한다.
6. `tests/problem-sheet.ts`만 먼저 실행해 기준 상태를 확인한다.
7. 사용자가 다음으로 요청한 기능부터 이어 구현한다. 프로젝트 저장, OCR, 본문 글꼴 교체 등 미구현 기능을 이미 있는 것으로 가정하지 않는다.

새 작업에 붙여 넣을 수 있는 시작 문구:

> `EDUTOOL_PDF_HANDOFF.md`와 `AGENTS.md`를 먼저 읽어 주세요. `METoTs/EduTool_PDF_Reader` 저장소의 `EduTool_PDF` 브랜치에 브랜딩, 한국어·초록 배경 기본값, PDF 영역 캡처와 A4 배치/저장, 모서리 크기 조절, Pretendard UI 전환, 원본 색상 보기, 드래그 미리보기 캐시를 저장했습니다. 새 환경에서 한국어 빌드를 재현하려면 `.work/translations.txt` 이관 또는 재생성도 필요합니다. 현재 구현을 보존하고 기능 테스트를 기준으로 다음 요청을 이어서 작업해 주세요.
