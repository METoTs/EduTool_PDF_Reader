/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

struct MainWindow;
struct CaptureList;

void ClearCaptureList(CaptureList*&);

bool CanCaptureProblem(MainWindow*);
void ShowProblemOnBoard(MainWindow*, int page, Rect area);
void StartProblemCapture(MainWindow*);
void ShowProblemSheet(MainWindow*);
void DestroyProblemSheet(MainWindow*);
bool MaybeSaveProblemSheet(MainWindow*);
bool ProblemSheetTranslate(MSG&);
bool UsePaperWorkspace(MainWindow*);
HWND GetPaperWorkspace(MainWindow*);
void LayoutPaperWorkspace(MainWindow*);
void RefreshPaperWorkspace(MainWindow*);
Color PaperWorkspaceCanvasColor();
