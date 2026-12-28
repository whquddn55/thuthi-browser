#include "edit_menu.h"

#include <QString>
#include <algorithm>

void AddEditItems(CefRefPtr<CefContextMenuParams> params,
                  CefRefPtr<CefMenuModel> model) {
  if (!params->GetMisspelledWord().empty()) {
    std::vector<CefString> words;
    params->GetDictionarySuggestions(words);
    const int count = std::min<int>(
        static_cast<int>(words.size()),
        MENU_ID_SPELLCHECK_SUGGESTION_LAST - MENU_ID_SPELLCHECK_SUGGESTION_0 +
            1);
    for (int i = 0; i < count; ++i) {
      QString word = QString::fromStdString(words.at(i).ToString());
      model->AddItem(MENU_ID_SPELLCHECK_SUGGESTION_0 + i,
                     word.replace("&", "&&").toStdString());
    }
    model->AddItem(MENU_ID_ADD_TO_DICTIONARY, "사전에 추가");
    model->AddSeparator();
  }
  const int state = params->GetEditStateFlags();
  const auto add = [&](int id, const char* label, int flag) {
    model->AddItem(id, label);
    model->SetEnabled(id, (state & flag) != 0);
  };
  add(MENU_ID_UNDO, "실행 취소", CM_EDITFLAG_CAN_UNDO);
  add(MENU_ID_REDO, "다시 실행", CM_EDITFLAG_CAN_REDO);
  model->AddSeparator();
  add(MENU_ID_CUT, "잘라내기", CM_EDITFLAG_CAN_CUT);
  add(MENU_ID_COPY, "복사", CM_EDITFLAG_CAN_COPY);
  add(MENU_ID_PASTE, "붙여넣기", CM_EDITFLAG_CAN_PASTE);
  add(MENU_ID_PASTE_MATCH_STYLE, "일반 텍스트로 붙여넣기",
      CM_EDITFLAG_CAN_PASTE);
  add(MENU_ID_SELECT_ALL, "모두 선택", CM_EDITFLAG_CAN_SELECT_ALL);
}
