// Copyright 2026 The Mast Authors

#ifndef MAST_BROWSER_WEBUI_MAST_NOTES_HANDLER_H_
#define MAST_BROWSER_WEBUI_MAST_NOTES_HANDLER_H_

#include <string>

#include "base/files/file_path.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/task/sequenced_task_runner.h"
#include "base/values.h"
#include "content/public/browser/web_ui_message_handler.h"

namespace mast {

// chrome://deck/notes (resources/notes.html): notes written in Markdown.
//
// Each note is a plain .md file in "<profile>/Deck Notes", named by an id
// this handler makes up, so the notes can be read, backed up or moved with
// any tool. A note that is deleted is moved to the folder "Deleted" inside
// it, never removed. Files are read and written on one sequence that is
// allowed to finish when the browser closes, and a write replaces the file
// in one step, so a crash leaves the old note or the new one, never half.
//
// The page never gets a path and never names a file: ids are checked here,
// every time.
//
//   notesList            -> mastNotes({notes: [{id, title, modified, size}],
//                                      deleted: [...], folder})
//   notesRead [id]       -> mastNote(id, text or null)
//   notesWrite [id, text]-> mastNoteSaved(id, ok), then mastNotes
//   notesNew             -> mastNoteMade(id), then mastNotes
//   notesDelete [id], notesRestore [id] -> mastNotes
//   notesFolder          opens the folder
class MastNotesHandler : public content::WebUIMessageHandler {
 public:
  MastNotesHandler();
  MastNotesHandler(const MastNotesHandler&) = delete;
  MastNotesHandler& operator=(const MastNotesHandler&) = delete;
  ~MastNotesHandler() override;

  // content::WebUIMessageHandler:
  void RegisterMessages() override;
  void OnJavascriptDisallowed() override;

 private:
  using Handler = void (MastNotesHandler::*)(const base::ListValue&);
  void On(const char* message, Handler handler);

  base::FilePath Folder();
  void List();

  void HandleList(const base::ListValue& args);
  void HandleRead(const base::ListValue& args);
  void HandleWrite(const base::ListValue& args);
  void HandleDraft(const base::ListValue& args);
  void HandleNew(const base::ListValue& args);
  void HandleDelete(const base::ListValue& args);
  void HandleRestore(const base::ListValue& args);
  void HandleFolder(const base::ListValue& args);

  void OnListed(base::DictValue notes);
  void OnRead(std::string id, base::Value text);
  void OnWritten(std::string id, bool ok);
  void OnMade(std::string id);
  void OnMoved(bool ok);
  void OnFolderReady(base::FilePath folder);

  // Writes the draft to its file, if there is one.
  void FlushDraft();

  // The note being typed, as the page last had it: sent on every pause of
  // a fraction of a second, kept here and not written. The page's own save
  // (notesWrite, half a second after the last key) replaces it. It is
  // written from here when the page goes away before that save comes: a
  // window closed right after the last key must not lose the last words.
  std::string draft_id_;
  std::string draft_text_;
  // Where it goes. Taken with the draft: when this object is going away the
  // page it belongs to may be half gone, and is not asked then.
  base::FilePath draft_folder_;

  scoped_refptr<base::SequencedTaskRunner> files_;
  base::WeakPtrFactory<MastNotesHandler> weak_factory_{this};
};

}  // namespace mast

#endif  // MAST_BROWSER_WEBUI_MAST_NOTES_HANDLER_H_
