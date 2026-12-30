#include "memoria/lexical_index/lexical_index.hpp"
#include "memoria/common/path_utils.hpp"
#include <sqlite3.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <unordered_set>
#include <limits>

namespace simulacrum::memoria {
namespace {
std::string lower(std::string s) { for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c))); return s; }
bool stop(const std::string& s) {
    static const std::unordered_set<std::string> words={"yang","dan","atau","di","ke","dari","untuk","pada","dengan","ini","itu","adalah","berapa","bagaimana","yang","the","and","or","for","with","this","that","what","how","is","are","of","to","in"};
    return words.count(s)!=0;
}
bool hard(const std::string& s) {
    bool alpha=false,digit=false,sep=false,camel=false,prevlow=false;
    for(unsigned char c:s) { if(std::isalpha(c)){alpha=true; camel |= prevlow && std::isupper(c); prevlow=std::islower(c);} else if(std::isdigit(c)){digit=true;prevlow=false;} else {sep |= c=='_'||c=='-'||c=='.'||c=='/'||c==':';prevlow=false;} }
    return (sep&&(alpha||digit))||camel||(alpha&&digit)||(!alpha&&s.size()>=2&&digit);
}
void bind_text(sqlite3_stmt* s,int i,const std::string& v){sqlite3_bind_text(s,i,v.data(),static_cast<int>(v.size()),SQLITE_TRANSIENT);}
}
LexicalIndex::~LexicalIndex(){close();}
bool LexicalIndex::is_open() const noexcept { std::lock_guard<std::mutex> l(mutex_); return db_!=nullptr; }
Result<void> LexicalIndex::open(const std::string& path,const LexicalIndexConfig& cfg){
 std::lock_guard<std::mutex> l(mutex_); if(db_){sqlite3_close_v2(db_);db_=nullptr;}
 if(cfg.sqlite_cache_kb<=0||cfg.sqlite_busy_timeout_ms<0||cfg.bm25_k1<=0||cfg.bm25_b<0||cfg.bm25_b>1)return Result<void>::error(MemoriaStatus::ErrorInvalidConfig,"Invalid lexical index config");
 std::string norm=path,err;if(path!=":memory:"){if(!normalize_absolute_file_path(path,norm,err))return Result<void>::error(MemoriaStatus::ErrorInvalidConfig,err);if(!ensure_parent_directory(norm,err))return Result<void>::error(MemoriaStatus::ErrorStorageIo,err);}
 if(sqlite3_open_v2(norm.c_str(),&db_,SQLITE_OPEN_READWRITE|SQLITE_OPEN_CREATE|SQLITE_OPEN_FULLMUTEX,nullptr)!=SQLITE_OK){std::string e=db_?sqlite3_errmsg(db_):"sqlite open failed";if(db_)sqlite3_close_v2(db_);db_=nullptr;return Result<void>::error(MemoriaStatus::ErrorDatabaseOpenFailed,e);}
 cfg_=cfg;sqlite3_busy_timeout(db_,cfg_.sqlite_busy_timeout_ms);auto r=init_schema_locked();if(r)r=load_corpus_stats_locked();if(!r){sqlite3_close_v2(db_);db_=nullptr;}return r;
}
void LexicalIndex::close(){std::lock_guard<std::mutex> l(mutex_);if(db_)sqlite3_close_v2(db_);db_=nullptr;total_docs_=total_doc_len_=0;}
Result<void> LexicalIndex::exec_locked(const char* sql)const{if(!db_)return Result<void>::error(MemoriaStatus::ErrorNotOpen,"LexicalIndex is closed");char* e=nullptr;if(sqlite3_exec(db_,sql,nullptr,nullptr,&e)!=SQLITE_OK){std::string m=e?e:sqlite3_errmsg(db_);sqlite3_free(e);return Result<void>::error(MemoriaStatus::ErrorStorageIo,m);}return Result<void>::success();}
Result<void> LexicalIndex::init_schema_locked(){std::string p="PRAGMA foreign_keys=ON;PRAGMA synchronous=NORMAL;PRAGMA cache_size=-"+std::to_string(cfg_.sqlite_cache_kb)+";PRAGMA journal_mode="+(cfg_.journal_mode==JournalMode::Wal?"WAL;":"TRUNCATE;");if(auto r=exec_locked(p.c_str());!r)return r;return exec_locked("CREATE TABLE IF NOT EXISTS lexical_docs(memory_id TEXT PRIMARY KEY,sector_id TEXT NOT NULL,doc_len INTEGER NOT NULL);CREATE TABLE IF NOT EXISTS lexical_terms(term TEXT NOT NULL,memory_id TEXT NOT NULL REFERENCES lexical_docs(memory_id) ON DELETE CASCADE,tf INTEGER NOT NULL,is_identifier INTEGER NOT NULL,PRIMARY KEY(term,memory_id));CREATE INDEX IF NOT EXISTS idx_lex_term ON lexical_terms(term);CREATE INDEX IF NOT EXISTS idx_lex_doc ON lexical_terms(memory_id);");}
Result<void> LexicalIndex::load_corpus_stats_locked(){sqlite3_stmt*s=nullptr;if(sqlite3_prepare_v2(db_,"SELECT COUNT(*),COALESCE(SUM(doc_len),0) FROM lexical_docs",-1,&s,nullptr)!=SQLITE_OK)return Result<void>::error(MemoriaStatus::ErrorStorageIo,sqlite3_errmsg(db_));if(sqlite3_step(s)==SQLITE_ROW){total_docs_=sqlite3_column_int64(s,0);total_doc_len_=sqlite3_column_int64(s,1);}sqlite3_finalize(s);return Result<void>::success();}
TokenizedText LexicalIndex::tokenize_and_extract(const std::string& text,const std::vector<std::string>& entities){
 TokenizedText o;std::unordered_set<std::string> ids;
 auto add=[&](std::string t,bool explicit_id){const bool is_identifier=explicit_id||hard(t);t=lower(t);if(is_identifier&&ids.insert(t).second)o.hard_identifiers.push_back(t);o.terms.push_back(t);size_t p=0;while(p<t.size()){while(p<t.size()&&!std::isalnum(static_cast<unsigned char>(t[p])))++p;size_t e=p;while(e<t.size()&&std::isalnum(static_cast<unsigned char>(t[e])))++e;if(e>p&&e-p>=2){auto x=t.substr(p,e-p);if(x!=t&&!stop(x))o.terms.push_back(x);}p=e;}};
 auto add_plain=[&](const std::string& t){auto x=lower(t);if(x.size()>=2&&!stop(x))o.terms.push_back(x);};
 for(size_t i=0;i<text.size();){char c=text[i];if(c=='\''||c=='"'||c=='`'){size_t e=text.find(c,i+1);if(e!=std::string::npos&&e>i+1){add(text.substr(i+1,e-i-1),true);i=e+1;continue;}}
 if(std::isalnum(static_cast<unsigned char>(c))||c=='_'||c=='-'||c=='.'||c=='/'||c==':'){size_t b=i++;while(i<text.size()){unsigned char n=text[i];if(!(std::isalnum(n)||text[i]=='_'||text[i]=='-'||text[i]=='.'||text[i]=='/'||text[i]==':'))break;++i;}auto t=text.substr(b,i-b);if(hard(t))add(t,false);else add_plain(t);continue;}++i;}
 for(const auto&e:entities)add(e,true);
 return o;
}
double LexicalIndex::compute_idf(size_t n,size_t df)noexcept{return n&&df?std::log(1.0+(static_cast<double>(n-df)+.5)/(static_cast<double>(df)+.5)):0.;}
Result<void> LexicalIndex::upsert_document(const std::string&id,const std::string&sector,const std::string&text,const std::vector<std::string>&entities){if(id.empty())return Result<void>::error(MemoriaStatus::ErrorInvalidConfig,"memory_id empty");auto t=tokenize_and_extract(text,entities);std::unordered_map<std::string,int> tf;std::unordered_set<std::string> ids(t.hard_identifiers.begin(),t.hard_identifiers.end());for(auto&x:t.terms)++tf[x];std::lock_guard<std::mutex>l(mutex_);if(!db_)return Result<void>::error(MemoriaStatus::ErrorNotOpen,"closed");if(auto r=exec_locked("BEGIN IMMEDIATE");!r)return r;auto fail=[&](std::string e){exec_locked("ROLLBACK");return Result<void>::error(MemoriaStatus::ErrorStorageIo,e);};
 sqlite3_stmt*s=nullptr;if(sqlite3_prepare_v2(db_,"DELETE FROM lexical_docs WHERE memory_id=?",-1,&s,nullptr)!=SQLITE_OK)return fail(sqlite3_errmsg(db_));bind_text(s,1,id);int rc=sqlite3_step(s);sqlite3_finalize(s);if(rc!=SQLITE_DONE)return fail(sqlite3_errmsg(db_));
 if(sqlite3_prepare_v2(db_,"INSERT INTO lexical_docs VALUES(?,?,?)",-1,&s,nullptr)!=SQLITE_OK) {
   return fail(sqlite3_errmsg(db_));
 }
bind_text(s,1,id);bind_text(s,2,sector);sqlite3_bind_int64(s,3,std::max<size_t>(1,t.terms.size()));rc=sqlite3_step(s);sqlite3_finalize(s);
if(rc!=SQLITE_DONE) return fail(sqlite3_errmsg(db_));
 if(sqlite3_prepare_v2(db_,"INSERT INTO lexical_terms VALUES(?,?,?,?)",-1,&s,nullptr)!=SQLITE_OK) {
   return fail(sqlite3_errmsg(db_));
 }
for(auto&kv:tf) {
  sqlite3_reset(s);
  sqlite3_clear_bindings(s);
  bind_text(s,1,kv.first);bind_text(s,2,id);
  sqlite3_bind_int(s,3,kv.second);
  sqlite3_bind_int(s,4,ids.count(kv.first));
  if(sqlite3_step(s)!=SQLITE_DONE) {
   auto e=std::string(sqlite3_errmsg(db_));
   sqlite3_finalize(s);
   return fail(e);
  }
 }
sqlite3_finalize(s);
if(auto r=exec_locked("COMMIT");!r) {
 exec_locked("ROLLBACK");
 return r;
}
return load_corpus_stats_locked();
}
Result<bool> LexicalIndex::remove_document(const std::string&id){std::lock_guard<std::mutex>l(mutex_);if(!db_)return Result<bool>::error(MemoriaStatus::ErrorNotOpen,"closed");sqlite3_stmt*s=nullptr;if(sqlite3_prepare_v2(db_,"DELETE FROM lexical_docs WHERE memory_id=?",-1,&s,nullptr)!=SQLITE_OK)return Result<bool>::error(MemoriaStatus::ErrorStorageIo,sqlite3_errmsg(db_));bind_text(s,1,id);int rc=sqlite3_step(s);int n=sqlite3_changes(db_);sqlite3_finalize(s);if(rc!=SQLITE_DONE)return Result<bool>::error(MemoriaStatus::ErrorStorageIo,sqlite3_errmsg(db_));load_corpus_stats_locked();return Result<bool>::success(n>0);}
Result<void> LexicalIndex::clear(){std::lock_guard<std::mutex>l(mutex_);if(!db_)return Result<void>::error(MemoriaStatus::ErrorNotOpen,"closed");if(auto r=exec_locked("DELETE FROM lexical_docs");!r)return r;total_docs_=total_doc_len_=0;return Result<void>::success();}
Result<LexicalQueryAnalysis> LexicalIndex::analyze_query_locked(const std::string&q)const{if(!db_)return Result<LexicalQueryAnalysis>::error(MemoriaStatus::ErrorNotOpen,"closed");auto t=tokenize_and_extract(q);LexicalQueryAnalysis a;a.corpus_doc_count=total_docs_;a.hard_identifiers=t.hard_identifiers;std::unordered_set<std::string> seen;for(auto&x:t.terms)if(seen.insert(x).second)a.terms.push_back(x);sqlite3_stmt*s=nullptr;if(sqlite3_prepare_v2(db_,"SELECT COUNT(*) FROM lexical_terms WHERE term=?",-1,&s,nullptr)!=SQLITE_OK)return Result<LexicalQueryAnalysis>::error(MemoriaStatus::ErrorStorageIo,sqlite3_errmsg(db_));std::unordered_map<std::string,size_t> dfs;for(auto&x:a.terms){sqlite3_reset(s);sqlite3_clear_bindings(s);bind_text(s,1,x);int rc=sqlite3_step(s);if(rc!=SQLITE_ROW){std::string err=sqlite3_errmsg(db_);sqlite3_finalize(s);return Result<LexicalQueryAnalysis>::error(MemoriaStatus::ErrorStorageIo,std::move(err));}size_t df=static_cast<size_t>(sqlite3_column_int64(s,0));dfs[x]=df;a.term_idf[x]=static_cast<float>(compute_idf(total_docs_,df));}for(auto&x:a.hard_identifiers){if(!dfs.count(x)){sqlite3_reset(s);bind_text(s,1,x);sqlite3_step(s);dfs[x]=sqlite3_column_int64(s,0);}if(total_docs_&&dfs[x]==0)a.oov_identifiers.push_back(x);}sqlite3_finalize(s);return Result<LexicalQueryAnalysis>::success(std::move(a));}
Result<LexicalQueryAnalysis> LexicalIndex::analyze_query(const std::string&q)const{std::lock_guard<std::mutex>l(mutex_);return analyze_query_locked(q);}
Result<LexicalSearchResult> LexicalIndex::search_bm25(const std::string&q,const std::vector<std::string>&sectors,size_t k)const{std::lock_guard<std::mutex>l(mutex_);auto ar=analyze_query_locked(q);if(!ar)return Result<LexicalSearchResult>::error(ar.status,ar.error_message);LexicalSearchResult out;out.analysis=ar.value;if(!k||!total_docs_)return Result<LexicalSearchResult>::success(std::move(out));std::unordered_set<std::string> sf(sectors.begin(),sectors.end()),hid(out.analysis.hard_identifiers.begin(),out.analysis.hard_identifiers.end());std::unordered_map<std::string,LexicalCandidateScore> scores;sqlite3_stmt*s=nullptr;if(sqlite3_prepare_v2(db_,"SELECT t.memory_id,d.sector_id,t.tf,d.doc_len FROM lexical_terms t JOIN lexical_docs d USING(memory_id) WHERE t.term=?",-1,&s,nullptr)!=SQLITE_OK)return Result<LexicalSearchResult>::error(MemoriaStatus::ErrorStorageIo,sqlite3_errmsg(db_));double avg=std::max(1.,double(total_doc_len_)/total_docs_),ideal=0;for(const auto&x:out.analysis.terms){const double idf=out.analysis.term_idf[x];ideal+=(idf>0.0)?idf:compute_idf(total_docs_,1);}ideal=std::max(ideal,1e-9);for(auto&t:out.analysis.terms){double idf=out.analysis.term_idf[t];if(!idf)continue;sqlite3_reset(s);bind_text(s,1,t);while(sqlite3_step(s)==SQLITE_ROW){std::string id=reinterpret_cast<const char*>(sqlite3_column_text(s,0)),sec=reinterpret_cast<const char*>(sqlite3_column_text(s,1));if(!sf.empty()&&!sf.count(sec))continue;double tf=sqlite3_column_int(s,2),dl=sqlite3_column_int(s,3),d=tf+cfg_.bm25_k1*(1-cfg_.bm25_b+cfg_.bm25_b*dl/avg);auto&v=scores[id];v.memory_id=id;v.sector_id=sec;v.bm25_raw+=float(idf*tf*(cfg_.bm25_k1+1)/d);v.matched_terms.push_back(t);if(hid.count(t))v.matched_identifiers.push_back(t);}}sqlite3_finalize(s);for(auto&kv:scores){auto&v=kv.second;v.bm25_normalized=std::min(1.f,v.bm25_raw/float(ideal));v.identifier_coverage=hid.empty()?1.f:float(v.matched_identifiers.size())/hid.size();out.hits.push_back(std::move(v));}std::sort(out.hits.begin(),out.hits.end(),[](auto&a,auto&b){return a.bm25_raw==b.bm25_raw?a.memory_id<b.memory_id:a.bm25_raw>b.bm25_raw;});if(out.hits.size()>k)out.hits.resize(k);return Result<LexicalSearchResult>::success(std::move(out));}
Result<std::unordered_map<std::string, LexicalCandidateScore>> LexicalIndex::score_candidates(
    const std::string& query,
    const std::vector<std::string>& candidate_ids,
    LexicalQueryAnalysis* out_analysis) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto analysis_result = analyze_query_locked(query);
    if (!analysis_result) {
        return Result<std::unordered_map<std::string, LexicalCandidateScore>>::error(
            analysis_result.status, analysis_result.error_message);
    }
    const LexicalQueryAnalysis& analysis = analysis_result.value;
    if (out_analysis) *out_analysis = analysis;

    std::unordered_map<std::string, LexicalCandidateScore> scores;
    if (candidate_ids.empty() || total_docs_ == 0) {
        return Result<std::unordered_map<std::string, LexicalCandidateScore>>::success(std::move(scores));
    }

    const double avgdl = std::max(1.0, static_cast<double>(total_doc_len_) / static_cast<double>(total_docs_));
    double ideal_idf_sum = 0.0;
    for (const auto& term : analysis.terms) {
        const auto it = analysis.term_idf.find(term);
        const double idf = it == analysis.term_idf.end() ? 0.0 : it->second;
        ideal_idf_sum += idf > 0.0 ? idf : compute_idf(total_docs_, 1);
    }
    if (ideal_idf_sum <= 1e-9) ideal_idf_sum = 1.0;

    const std::unordered_set<std::string> query_terms(analysis.terms.begin(), analysis.terms.end());
    const std::unordered_set<std::string> query_ids(analysis.hard_identifiers.begin(), analysis.hard_identifiers.end());
    sqlite3_stmt* doc_stmt = nullptr;
    sqlite3_stmt* term_stmt = nullptr;
    if (sqlite3_prepare_v2(db_, "SELECT sector_id, doc_len FROM lexical_docs WHERE memory_id=?", -1,
                           &doc_stmt, nullptr) != SQLITE_OK ||
        sqlite3_prepare_v2(db_, "SELECT term, tf FROM lexical_terms WHERE memory_id=?", -1,
                           &term_stmt, nullptr) != SQLITE_OK) {
        const std::string error = sqlite3_errmsg(db_);
        if (doc_stmt) sqlite3_finalize(doc_stmt);
        if (term_stmt) sqlite3_finalize(term_stmt);
        return Result<std::unordered_map<std::string, LexicalCandidateScore>>::error(
            MemoriaStatus::ErrorStorageIo, error);
    }

    for (const auto& id : candidate_ids) {
        if (scores.count(id)) continue;
        sqlite3_reset(doc_stmt);
        sqlite3_clear_bindings(doc_stmt);
        bind_text(doc_stmt, 1, id);
        const int doc_rc = sqlite3_step(doc_stmt);
        if (doc_rc == SQLITE_DONE) continue;
        if (doc_rc != SQLITE_ROW) {
            const std::string error = sqlite3_errmsg(db_);
            sqlite3_finalize(doc_stmt);
            sqlite3_finalize(term_stmt);
            return Result<std::unordered_map<std::string, LexicalCandidateScore>>::error(
                MemoriaStatus::ErrorStorageIo, error);
        }

        const auto* sector_text = reinterpret_cast<const char*>(sqlite3_column_text(doc_stmt, 0));
        const double doc_len = std::max(1.0, static_cast<double>(sqlite3_column_int64(doc_stmt, 1)));
        LexicalCandidateScore score;
        score.memory_id = id;
        score.sector_id = sector_text ? sector_text : "";
        double raw_score = 0.0;

        sqlite3_reset(term_stmt);
        sqlite3_clear_bindings(term_stmt);
        bind_text(term_stmt, 1, id);
        int term_rc = SQLITE_OK;
        while ((term_rc = sqlite3_step(term_stmt)) == SQLITE_ROW) {
            const auto* term_text = reinterpret_cast<const char*>(sqlite3_column_text(term_stmt, 0));
            if (!term_text) continue;
            const std::string term(term_text);
            if (!query_terms.count(term)) continue;

            const auto idf_it = analysis.term_idf.find(term);
            const double idf = idf_it == analysis.term_idf.end() ? 0.0 : idf_it->second;
            const double tf = static_cast<double>(sqlite3_column_int(term_stmt, 1));
            const double denom = tf + cfg_.bm25_k1 *
                (1.0 - cfg_.bm25_b + cfg_.bm25_b * (doc_len / avgdl));
            raw_score += idf * (tf * (cfg_.bm25_k1 + 1.0)) / std::max(1e-9, denom);
            score.matched_terms.push_back(term);
            if (query_ids.count(term)) score.matched_identifiers.push_back(term);
        }
        if (term_rc != SQLITE_DONE) {
            const std::string error = sqlite3_errmsg(db_);
            sqlite3_finalize(doc_stmt);
            sqlite3_finalize(term_stmt);
            return Result<std::unordered_map<std::string, LexicalCandidateScore>>::error(
                MemoriaStatus::ErrorStorageIo, error);
        }

        score.bm25_raw = static_cast<float>(raw_score);
        score.bm25_normalized = std::min(1.0f, static_cast<float>(raw_score / ideal_idf_sum));
        score.identifier_coverage = query_ids.empty() ? 1.0f :
            static_cast<float>(score.matched_identifiers.size()) / static_cast<float>(query_ids.size());
        scores.emplace(id, std::move(score));
    }

    sqlite3_finalize(doc_stmt);
    sqlite3_finalize(term_stmt);
    return Result<std::unordered_map<std::string, LexicalCandidateScore>>::success(std::move(scores));
}
size_t LexicalIndex::document_count()const{std::lock_guard<std::mutex>l(mutex_);return total_docs_;}
} // namespace simulacrum::memoria
