/* Copyright (c) 2023 Renmin University of China
RMDB is licensed under Mulan PSL v2.
You can use this software according to the terms and conditions of the Mulan PSL v2.
You may obtain a copy of Mulan PSL v2 at:
        http://license.coscl.org.cn/MulanPSL2
THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND,
EITHER EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT,
MERCHANTABILITY OR FIT FOR A PARTICULAR PURPOSE.
See the Mulan PSL v2 for more details. */

#pragma once
#include "execution_defs.h"
#include "execution_manager.h"
#include "executor_abstract.h"
#include "index_changes.h"
#include "system/sm.h"

class UpdateExecutor : public AbstractExecutor {
   private:
    TabMeta tab_;
    std::vector<Condition> conds_;
    RmFileHandle *fh_;
    std::vector<Rid> rids_;
    std::string tab_name_;
    std::vector<SetClause> set_clauses_;
    SmManager *sm_manager_;

   public:
    UpdateExecutor(SmManager *sm_manager, const std::string &tab_name, std::vector<SetClause> set_clauses,
                   std::vector<Condition> conds, std::vector<Rid> rids, Context *context) {
        sm_manager_ = sm_manager;
        tab_name_ = tab_name;
        set_clauses_ = set_clauses;
        tab_ = sm_manager_->db_.get_table(tab_name);
        fh_ = sm_manager_->fhs_.at(tab_name).get();
        conds_ = conds;
        rids_ = rids;
        context_ = context;
    }
    std::unique_ptr<RmRecord> Next() override {
        struct RowChange {
            Rid rid;
            std::unique_ptr<RmRecord> before;
            std::unique_ptr<RmRecord> after;
        };
        std::vector<RowChange> rows;
        rows.reserve(rids_.size());
        IndexChanges indexes(context_);
        for (const Rid &rid : rids_) {
            auto before = fh_->get_record(rid, context_);
            auto after = std::make_unique<RmRecord>(*before);
            for (const auto &clause : set_clauses_) {
                auto col = tab_.get_col(clause.lhs.col_name);
                std::memcpy(after->data + col->offset, clause.rhs.raw->data, col->len);
            }
            indexes.stage(*sm_manager_, tab_, rid, before->data, after->data);
            rows.push_back({rid, std::move(before), std::move(after)});
        }

        indexes.apply();
        size_t written = 0;
        try {
            for (const auto &row : rows) {
                fh_->update_record(row.rid, row.after->data, context_);
                ++written;
            }
        } catch (...) {
            while (written > 0) {
                const auto &row = rows[--written];
                fh_->update_record(row.rid, row.before->data, context_);
            }
            indexes.undo();
            throw;
        } 
        if(context_->txn_->get_txn_mode()){
            for(const auto &row : rows){
                context_->txn_->append_write_record(
                new WriteRecord(WType::UPDATE_TUPLE,tab_name_,row.rid,*row.before)
            );
            }
        }
        return nullptr;
        
    }

    Rid &rid() override { return _abstract_rid; }
};