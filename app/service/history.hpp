#pragma once
#include <fcc/model.hpp>

namespace fcc {
// A reader sees either a complete, immutable pair of drawings and its exact
// blueprint, or no entry. Publishing only happens after the job still owns
// its plan. No live session or compiler context is needed to read a record.
class HistoryDraft {
    fs::path staging, destination;
public:
    HistoryDraft()=default;
    HistoryDraft(const HistoryDraft&)=delete;
    ~HistoryDraft();
    void stage(const fs::path& root,const Plan& plan,const Result& result,bool web,double compileMs);
    string publish();
};
J historyIndex(const fs::path& root);
J historyEntry(const fs::path& root,const string& key);
bool trimHistory(const fs::path& root,int limit,const string& newest);
string historyTitle(const J& plan);
} // namespace fcc
