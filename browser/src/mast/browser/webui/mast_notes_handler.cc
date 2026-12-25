// Copyright 2026 The Mast Authors

#include "mast/browser/webui/mast_notes_handler.h"

#include <algorithm>
#include <string_view>
#include <utility>
#include <vector>

#include "base/files/file_enumerator.h"
#include "base/files/file_util.h"
#include "base/files/important_file_writer.h"
#include "base/functional/bind.h"
#include "base/rand_util.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"
#include "base/strings/stringprintf.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "chrome/browser/platform_util.h"
#include "chrome/browser/profiles/profile.h"
#include "content/public/browser/web_ui.h"
#include "mast/common/mast_product.h"

namespace mast {

namespace {

// A note is text someone typed: this is far more than that, and keeps a
// runaway page from filling the disk.
constexpr size_t kLargestNote = 2 * 1024 * 1024;
constexpr size_t kMostNotes = 5000;
constexpr size_t kLongestTitle = 90;
constexpr char kDeleted[] = "Deleted";

// An id is what this file made up: "n", then digits, a dash and hex digits.
// Anything else (a path, dots, a slash) is not an id.
bool IsId(std::string_view id) {
  if (id.size() < 3 || id.size() > 40 || id[0] != 'n') {
    return false;
  }
  return std::all_of(id.begin() + 1, id.end(), [](char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || c == '-';
  });
}

std::string NewId() {
  return base::StringPrintf(
      "n%lld-%04x",
      static_cast<long long>(base::Time::Now().InMillisecondsSinceUnixEpoch()),
      static_cast<unsigned>(base::RandGenerator(0x10000)));
}

base::FilePath FileOf(const base::FilePath& folder, const std::string& id) {
  return folder.AppendASCII(id + ".md");
}

// The first line with something on it, without the signs Markdown puts in
// front of a heading or a list.
std::string TitleOf(std::string_view text) {
  for (std::string_view line : base::SplitStringPiece(
           text, "\n", base::TRIM_WHITESPACE, base::SPLIT_WANT_NONEMPTY)) {
    line = base::TrimString(line, "#>-*+ \t", base::TRIM_LEADING);
    line = base::TrimWhitespaceASCII(line, base::TRIM_ALL);
    if (line.empty()) {
      continue;
    }
    std::string title(line.substr(0, kLongestTitle));
    // Never half a character.
    while (!title.empty() && !base::IsStringUTF8(title)) {
      title.pop_back();
    }
    return title;
  }
  return std::string();
}

base::ListValue NotesIn(const base::FilePath& folder) {
  struct Note {
    std::string id;
    std::string title;
    base::Time modified;
    int64_t size = 0;
  };
  std::vector<Note> notes;
  base::FileEnumerator files(folder, /*recursive=*/false,
                             base::FileEnumerator::FILES,
                             FILE_PATH_LITERAL("*.md"));
  for (base::FilePath file = files.Next();
       !file.empty() && notes.size() < kMostNotes; file = files.Next()) {
    const std::string id = file.BaseName().RemoveExtension().MaybeAsASCII();
    if (!IsId(id)) {
      continue;
    }
    Note note;
    note.id = id;
    note.modified = files.GetInfo().GetLastModifiedTime();
    note.size = files.GetInfo().GetSize();
    // The start of the file is enough for the title.
    std::string start;
    base::ReadFileToStringWithMaxSize(file, &start, 1024);
    note.title = TitleOf(start);
    notes.push_back(std::move(note));
  }
  std::sort(notes.begin(), notes.end(), [](const Note& a, const Note& b) {
    return a.modified != b.modified ? a.modified > b.modified : a.id > b.id;
  });
  base::ListValue list;
  for (const Note& note : notes) {
    base::DictValue entry;
    entry.Set("id", note.id);
    entry.Set("title", note.title);
    entry.Set("modified", static_cast<double>(
                              note.modified.InMillisecondsSinceUnixEpoch()));
    entry.Set("size", static_cast<double>(note.size));
    list.Append(std::move(entry));
  }
  return list;
}

base::DictValue ListNotes(base::FilePath folder) {
  base::DictValue found;
  found.Set("notes", NotesIn(folder));
  found.Set("deleted", NotesIn(folder.AppendASCII(kDeleted)));
  found.Set("folder", folder.AsUTF8Unsafe());
  return found;
}

base::Value ReadNote(base::FilePath folder, std::string id) {
  std::string text;
  if (!base::ReadFileToStringWithMaxSize(FileOf(folder, id), &text,
                                         kLargestNote) ||
      !base::IsStringUTF8(text)) {
    return base::Value();
  }
  return base::Value(std::move(text));
}

bool WriteNote(base::FilePath folder, std::string id, std::string text) {
  return base::CreateDirectory(folder) &&
         base::ImportantFileWriter::WriteFileAtomically(FileOf(folder, id),
                                                        text);
}

// Moves a note into "Deleted" or back out of it.
bool MoveNote(base::FilePath folder, std::string id, bool to_deleted) {
  const base::FilePath deleted = folder.AppendASCII(kDeleted);
  const base::FilePath from = FileOf(to_deleted ? folder : deleted, id);
  const base::FilePath to = FileOf(to_deleted ? deleted : folder, id);
  if (!base::PathExists(from) || base::PathExists(to)) {
    return false;
  }
  return base::CreateDirectory(to.DirName()) && base::Move(from, to);
}

}  // namespace

MastNotesHandler::MastNotesHandler()
    : files_(base::ThreadPool::CreateSequencedTaskRunner(
          {base::MayBlock(), base::TaskPriority::USER_VISIBLE,
           base::TaskShutdownBehavior::BLOCK_SHUTDOWN})) {}

MastNotesHandler::~MastNotesHandler() {
  FlushDraft();
}

void MastNotesHandler::On(const char* message, Handler handler) {
  web_ui()->RegisterMessageCallback(
      message, base::BindRepeating(handler, base::Unretained(this)));
}

void MastNotesHandler::RegisterMessages() {
  On("notesList", &MastNotesHandler::HandleList);
  On("notesRead", &MastNotesHandler::HandleRead);
  On("notesWrite", &MastNotesHandler::HandleWrite);
  On("notesDraft", &MastNotesHandler::HandleDraft);
  On("notesNew", &MastNotesHandler::HandleNew);
  On("notesDelete", &MastNotesHandler::HandleDelete);
  On("notesRestore", &MastNotesHandler::HandleRestore);
  On("notesFolder", &MastNotesHandler::HandleFolder);
}

void MastNotesHandler::OnJavascriptDisallowed() {
  // The page is going (closed, reloaded, gone elsewhere).
  FlushDraft();
  weak_factory_.InvalidateWeakPtrs();
}

void MastNotesHandler::FlushDraft() {
  if (draft_id_.empty()) {
    return;
  }
  // The files' task runner finishes what it was given before the browser
  // quits (BLOCK_SHUTDOWN).
  files_->PostTask(FROM_HERE,
                   base::BindOnce(base::IgnoreResult(&WriteNote),
                                  draft_folder_, std::move(draft_id_),
                                  std::move(draft_text_)));
  draft_id_.clear();
  draft_text_.clear();
}

base::FilePath MastNotesHandler::Folder() {
  // A private window writes in the same notes: they are the person's own
  // files, not something a site left behind.
  Profile* profile = Profile::FromWebUI(web_ui())->GetOriginalProfile();
  return profile->GetPath().AppendASCII(std::string(kProductName) + " Notes");
}

void MastNotesHandler::List() {
  files_->PostTaskAndReplyWithResult(
      FROM_HERE, base::BindOnce(&ListNotes, Folder()),
      base::BindOnce(&MastNotesHandler::OnListed, weak_factory_.GetWeakPtr()));
}

void MastNotesHandler::HandleList(const base::ListValue& args) {
  AllowJavascript();
  FlushDraft();
  List();
}

void MastNotesHandler::HandleRead(const base::ListValue& args) {
  AllowJavascript();
  if (args.empty() || !args[0].is_string() || !IsId(args[0].GetString())) {
    return;
  }
  const std::string id = args[0].GetString();
  FlushDraft();
  files_->PostTaskAndReplyWithResult(
      FROM_HERE, base::BindOnce(&ReadNote, Folder(), id),
      base::BindOnce(&MastNotesHandler::OnRead, weak_factory_.GetWeakPtr(),
                     id));
}

void MastNotesHandler::HandleWrite(const base::ListValue& args) {
  AllowJavascript();
  if (args.size() < 2 || !args[0].is_string() || !args[1].is_string() ||
      !IsId(args[0].GetString())) {
    return;
  }
  const std::string id = args[0].GetString();
  const std::string& text = args[1].GetString();
  if (text.size() > kLargestNote) {
    OnWritten(id, false);
    return;
  }
  // This is the newer text of that note; another note's draft is written.
  if (draft_id_ == id) {
    draft_id_.clear();
    draft_text_.clear();
  }
  FlushDraft();
  files_->PostTaskAndReplyWithResult(
      FROM_HERE, base::BindOnce(&WriteNote, Folder(), id, text),
      base::BindOnce(&MastNotesHandler::OnWritten, weak_factory_.GetWeakPtr(),
                     id));
}

// args: [id, text]. Kept, not written (see draft_id_). No answer.
void MastNotesHandler::HandleDraft(const base::ListValue& args) {
  AllowJavascript();
  if (args.size() < 2 || !args[0].is_string() || !args[1].is_string() ||
      !IsId(args[0].GetString()) ||
      args[1].GetString().size() > kLargestNote) {
    return;
  }
  if (draft_id_ != args[0].GetString()) {
    FlushDraft();
  }
  draft_id_ = args[0].GetString();
  draft_text_ = args[1].GetString();
  draft_folder_ = Folder();
}

void MastNotesHandler::HandleNew(const base::ListValue& args) {
  AllowJavascript();
  FlushDraft();
  const std::string id = NewId();
  files_->PostTaskAndReplyWithResult(
      FROM_HERE, base::BindOnce(&WriteNote, Folder(), id, std::string()),
      base::BindOnce(
          [](base::WeakPtr<MastNotesHandler> self, std::string id, bool ok) {
            if (self && ok) {
              self->OnMade(std::move(id));
            }
          },
          weak_factory_.GetWeakPtr(), id));
}

void MastNotesHandler::HandleDelete(const base::ListValue& args) {
  AllowJavascript();
  FlushDraft();
  if (args.empty() || !args[0].is_string() || !IsId(args[0].GetString())) {
    return;
  }
  files_->PostTaskAndReplyWithResult(
      FROM_HERE,
      base::BindOnce(&MoveNote, Folder(), args[0].GetString(), true),
      base::BindOnce(&MastNotesHandler::OnMoved, weak_factory_.GetWeakPtr()));
}

void MastNotesHandler::HandleRestore(const base::ListValue& args) {
  AllowJavascript();
  FlushDraft();
  if (args.empty() || !args[0].is_string() || !IsId(args[0].GetString())) {
    return;
  }
  files_->PostTaskAndReplyWithResult(
      FROM_HERE,
      base::BindOnce(&MoveNote, Folder(), args[0].GetString(), false),
      base::BindOnce(&MastNotesHandler::OnMoved, weak_factory_.GetWeakPtr()));
}

void MastNotesHandler::HandleFolder(const base::ListValue& args) {
  AllowJavascript();
  const base::FilePath folder = Folder();
  files_->PostTaskAndReply(
      FROM_HERE,
      base::BindOnce(base::IgnoreResult(&base::CreateDirectory), folder),
      base::BindOnce(&MastNotesHandler::OnFolderReady,
                     weak_factory_.GetWeakPtr(), folder));
}

void MastNotesHandler::OnFolderReady(base::FilePath folder) {
  platform_util::OpenItem(
      Profile::FromWebUI(web_ui())->GetOriginalProfile(), folder,
      platform_util::OPEN_FOLDER, platform_util::OpenOperationCallback());
}

void MastNotesHandler::OnListed(base::DictValue notes) {
  if (IsJavascriptAllowed()) {
    CallJavascriptFunction("mastNotes", notes);
  }
}

void MastNotesHandler::OnRead(std::string id, base::Value text) {
  if (IsJavascriptAllowed()) {
    CallJavascriptFunction("mastNote", base::Value(id), text);
  }
}

void MastNotesHandler::OnWritten(std::string id, bool ok) {
  if (IsJavascriptAllowed()) {
    CallJavascriptFunction("mastNoteSaved", base::Value(id), base::Value(ok));
    List();
  }
}

void MastNotesHandler::OnMade(std::string id) {
  if (IsJavascriptAllowed()) {
    CallJavascriptFunction("mastNoteMade", base::Value(id));
    List();
  }
}

void MastNotesHandler::OnMoved(bool ok) {
  if (IsJavascriptAllowed()) {
    List();
  }
}

}  // namespace mast
