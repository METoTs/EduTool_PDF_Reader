/* Copyright 2022 the SumatraPDF project authors (see AUTHORS file).
   License: Simplified BSD (see COPYING.BSD) */

#include "base/Base.h"
#include "base/LzmaSimpleArchive.h"
#include "EmbeddedResources.h"

#include "SumatraConfig.h"

#include "resource.h"
#include "Version.h"
#include "Translations.h"

namespace trans {

// defined in Trans*_txt.cpp
extern int gLangsCount;
extern SeqStrings gLangNames;
extern SeqStrings gLangCodes;
extern const LANGID* GetLangIds();
extern bool IsLangRtl(int langIdx);
} // namespace trans

namespace trans {

// used locally, gCurrLangCode is a view into gLangCodes
static Str gCurrLangCode;
static int gCurrLangIdx = 0;
static bool gRequestedKorean = false;
// for each translation: english string followed by a translation
static StrVec* gTranslationCache = nullptr;

static TempStr UnescapeTemp(Str sOrig) {
    TempStr s = str::DupTemp(sOrig);
    char* unescaped = s.s;
    char* dst = s.s;
    char* src = s.s;
    char c, c2;
    while (*src) {
        c = *src++;
        if (c != '\\') {
            *dst++ = c;
            continue;
        }
        c2 = *src;
        switch (c2) {
            case '\\':
                *dst++ = '\\';
                break;
            case 't':
                *dst++ = '\t';
                break;
            case 'n':
                *dst++ = '\n';
                break;
            case 'r':
                *dst++ = '\r';
                break;
            default:
                *dst++ = c;
                break;
        }
        src++;
    }
    *dst = 0;
    return s;
}

static void FreeTranslations() {
    delete gTranslationCache;
    gTranslationCache = nullptr;
}

static void ParseTranslationsTxt(Str d, Str langCode) {
    TempStr langCodePref = str::JoinTemp(langCode, StrL(":"));

    StrVec lines;
    Split(&lines, d, StrL("\n"), true);
    int nStrings = 0;
    for (Str l : lines) {
        if (l && l.s[0] == ':') {
            nStrings++;
        }
    }
    int nLines = len(lines);
    logf("ParseTranslationsTxt: %d lines, nStrings: %d\n", nLines, nStrings);

    delete gTranslationCache;
    gTranslationCache = new StrVec();
    auto* c = gTranslationCache;
    int nUntranslated = 0;

    Str orig;
    Str trans;
    int i = 2; // skip first 2 header lines
    while (i < nLines) {
        Str origLine = lines[i];
        ReportDebugIf(len(origLine) == 0 || origLine.s[0] != ':');
        orig = Str(origLine.s + 1, origLine.len - 1);
        i++;
        trans = {};
        while (i < nLines && lines[i] && lines[i].s[0] != ':') {
            if (len(trans) == 0) {
                Str line = lines[i];
                if (str::TrimPrefix(line, langCodePref)) {
                    trans = line;
                }
            }
            i++;
        }
        if (len(trans) == 0) {
            nUntranslated++;
        }
        TempStr unescaped = UnescapeTemp(orig);
        c->Append(unescaped);
        if (len(trans) == 0) {
            c->Append({});
            continue;
        }
        unescaped = UnescapeTemp(trans);
        c->Append(unescaped);
    }
    ReportDebugIf(len(*c) != nStrings * 2);
    if (nUntranslated > 0 && !str::Eq(langCodePref, StrL("en:"))) {
        logf("Untranslated strings: %d for lang '%s'\n", nUntranslated, langCodePref);
    }
}

// don't free the result
static Str GetCatalogTranslation(Str s) {
    // These local editor labels are not part of the upstream translation catalog.
    if (str::Eq(s, StrL("문제 캡처")) || str::Eq(s, StrL("A4 배치")) || str::Eq(s, StrL("A4 문제 배치")) ||
        str::Eq(s, StrL("원본 색상")) || str::Eq(s, StrL("글꼴 전환"))) {
        return s;
    }
    if (gCurrLangIdx == 0) {
        // 0 is english, no translation needed
        return s;
    }
    auto* c = gTranslationCache;
    if (!c) {
        // translations failed to load (e.g. corrupted resource data)
        return s;
    }
    int n = len(*c);
    ReportDebugIf(n % 2 != 0);
    n = n / 2;
    int sLen = len(s);
    for (int i = 0; i < n; i++) {
        int idx = i * 2;
        Str s2 = c->At(idx);
        if (s2.len == sLen && str::Eq(s, s2)) {
            Str tr = c->At(idx + 1);
            if (len(tr) == 0) {
                logf("Didn't find translation for '%s'\n", s);
                return s;
            }
            // special case of "Change Language"
            // if we accidentally change language, we want be able to
            // change it back so add ("Change Language") to translation
            if (str::ContainsI(s, StrL("Change Language")) && !str::ContainsI(tr, StrL("Change Language"))) {
                tr = str::JoinTemp(tr, StrL(" (Change Language)"));
            }
            return tr;
        }
    }
    ReportDebugIf(true);
    return s;
}

static Str KoreanHomeLabel(Str s) {
    const Str labels[][2] = {
        {StrL("Home"), StrL("홈")},
        {StrL("&Open..."), StrL("문서 열기(&O)...")},
        {StrL("Open"), StrL("문서 열기")},
        {StrL("Search %d files (Ctrl + F)"), StrL("최근 문서 %d개 검색 (Ctrl + F)")},
        {StrL("Recently Opened"), StrL("최근 문서")},
        {StrL("Frequently Read"), StrL("자주 여는 문서")},
        {StrL("Show frequently read"), StrL("자주 여는 문서 표시")},
        {StrL("Show as thumbnails"), StrL("미리보기로 보기")},
        {StrL("Show as list"), StrL("목록으로 보기")},
        {StrL("Command Palette"), StrL("모든 명령")},
        {StrL("Keyboard Shortcuts"), StrL("단축키 안내")},
        {StrL("Pin"), StrL("고정")},
        {StrL("Unpin"), StrL("고정 해제")},
        {StrL("Remove from Frequently Read"), StrL("최근 문서에서 제거")},
        {StrL("Page:"), StrL("페이지:")},
        {StrL("Chapter:"), StrL("장:")},
        {StrL("Print"), StrL("인쇄")},
        {StrL("Previous Page"), StrL("이전 페이지")},
        {StrL("Next Page"), StrL("다음 페이지")},
        {StrL("Back"), StrL("뒤로")},
        {StrL("Forward"), StrL("앞으로")},
        {StrL("Find"), StrL("검색")},
        {StrL("Zoom Out"), StrL("축소")},
        {StrL("Zoom In"), StrL("확대")},
        {StrL("Fit a Single Page"), StrL("한 페이지 맞춤")},
        {StrL("Fit Width and Show Pages Continuously"), StrL("너비 맞춤 · 연속 보기")},
        {StrL("Rotate &Left"), StrL("왼쪽으로 회전(&L)")},
        {StrL("Rotate &Right"), StrL("오른쪽으로 회전(&R)")},
        {StrL("Read Aloud"), StrL("소리 내어 읽기")},
        {StrL("Show Menu"), StrL("메뉴 열기")},
        {StrL("Close"), StrL("닫기")},
        {StrL("Close Tab"), StrL("탭 닫기")},
        {StrL("New Tab"), StrL("새 탭")},
        {StrL("Help"), StrL("도움말")},
    };
    for (const auto& pair : labels) {
        if (str::Eq(s, pair[0])) return pair[1];
    }
    return {};
}

Str GetTranslation(Str s) {
    if (gRequestedKorean) {
        Str local = KoreanHomeLabel(s);
        if (local) return local;
    }
    Str translated = GetCatalogTranslation(s);
    if (str::Contains(translated, StrL("SumatraPDF"))) {
        return str::ReplaceTemp(translated, StrL("SumatraPDF"), StrL(kAppDisplayName));
    }
    return translated;
}

int GetLangsCount() {
    return gLangsCount;
}

Str GetCurrentLangCode() {
    return gCurrLangCode;
}

// when we can't load translations, reset the language to english so that
// GetTranslation() doesn't try to use a gTranslationCache that was never built
static void FallbackToEnglish() {
    gCurrLangIdx = 0;
    gCurrLangCode = GetLangCodeByIdxTemp(0);
}

void SetCurrentLangByCode(Str langCode) {
    gRequestedKorean = str::Eq(langCode, StrL("kr"));
    if (str::Eq(langCode, gCurrLangCode)) {
        return;
    }

    int idx = SeqStrIndex(gLangCodes, langCode);
    if (idx < 0) {
        logf("SetCurrentLangByCode: unknown lang code: '%s'\n", langCode);
        // set to English
        idx = 0;
    }
    ReportDebugIf(-1 == idx);
    gCurrLangIdx = idx;
    gCurrLangCode = GetLangCodeByIdxTemp(idx);
    if (idx == 0 && !gIsDebugBuild) {
        // perf: in release builds we skip parsing translations for english
        // in debug we want to execute this code to catch errors
        return;
    }
    int dataSize = 0;
    u8* data = GetEmbeddedFileData(StrL("translations.txt"), &dataSize);
    if (!data) {
        logf("SetCurrentLangByCode: translations.txt not found in IDR_EMBEDDED_PAK\n");
        FallbackToEnglish();
        return;
    }
    logf("SetCurrentLangByCode: translations.txt uncompressed=%d\n", dataSize);
    // empty file is expected when TRANS_UPLOAD_SECRET was missing at build time
    if (dataSize <= 0) {
        logf("SetCurrentLangByCode: translations.txt is empty (no translations available)\n");
        free(data);
        FallbackToEnglish();
        return;
    }
    Str d = Str((char*)data, dataSize);
    // whitespace-only / header-only with no strings: treat as empty
    bool hasString = false;
    for (int i = 0; i < d.len; i++) {
        if (d.s[i] == ':' && (i == 0 || d.s[i - 1] == '\n')) {
            hasString = true;
            break;
        }
    }
    if (!hasString) {
        logf("SetCurrentLangByCode: translations.txt has no strings (no translations available)\n");
        free(data);
        FallbackToEnglish();
        return;
    }
    ParseTranslationsTxt(d, langCode);
    free(data);
}

Str ValidateLangCode(Str langCode) {
    if (len(langCode) == 0) return {};
    int idx = SeqStrIndex(gLangCodes, langCode);
    if (idx < 0) {
        return {};
    }
    return GetLangCodeByIdxTemp(idx);
}

TempStr GetLangCodeByIdxTemp(int idx) {
    return SeqStrByIndex(gLangCodes, idx);
}

TempStr GetLangNameByIdxTemp(int idx) {
    return SeqStrByIndex(gLangNames, idx);
}

bool IsCurrLangRtl() {
    return IsLangRtl(gCurrLangIdx);
}

Str DetectUserLang() {
    const LANGID* langIds = GetLangIds();
    LANGID langId = GetUserDefaultUILanguage();
    // try the exact match
    for (int i = 0; i < gLangsCount; i++) {
        if (langId == langIds[i]) {
            return GetLangCodeByIdxTemp(i);
        }
    }

    // see if we have a translation in a language that has the same
    // primary id as user's language and neutral sublang
    LANGID userLangIdNeutral = MAKELANGID(PRIMARYLANGID(langId), SUBLANG_NEUTRAL);
    for (int i = 0; i < gLangsCount; i++) {
        if (userLangIdNeutral == langIds[i]) {
            return GetLangCodeByIdxTemp(i);
        }
    }

    return StrL("en");
}

void Destroy() {
    FreeTranslations();
}

} // namespace trans

Str Tr(Str s) {
    return trans::GetTranslation(s);
}
