/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: GPLv3 */

struct MainWindow;

void StartProblemCapture(MainWindow*);
void ShowProblemSheet(MainWindow*);
void DestroyProblemSheet(MainWindow*);
bool MaybeSaveProblemSheet(MainWindow*);
bool ProblemSheetTranslate(MSG&);
