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
#include "index/ix.h"
#include "system/sm.h"

class SeqScanExecutor : public AbstractExecutor {
   private:
    std::string tab_name_;              // 表的名称
    std::vector<Condition> conds_;      // scan的条件
    RmFileHandle *fh_;                  // 表的数据文件句柄
    std::vector<ColMeta> cols_;         // scan后生成的记录的字段
    size_t len_;                        // scan后生成的每条记录的长度
    std::vector<Condition> fed_conds_;  // 同conds_，两个字段相同

    Rid rid_;
    std::unique_ptr<RecScan> scan_;     // table_iterator

    SmManager *sm_manager_;

    bool matches_op(int cmp, CompOp op) const {
        switch (op) {
            case OP_EQ: return cmp == 0;
            case OP_NE: return cmp != 0;
            case OP_LT: return cmp < 0;
            case OP_GT: return cmp > 0;
            case OP_LE: return cmp <= 0;
            case OP_GE: return cmp >= 0;
        }
        throw InternalError("Unknown comparison operator");
    }

    bool matches_condition(const RmRecord& record, const Condition& cond) {
        auto lhs_col = get_col(cols_, cond.lhs_col);
        const char* lhs = record.data + lhs_col->offset;

        const char* rhs;
        int rhs_len;
        if (cond.is_rhs_val) {
            rhs = cond.rhs_val.raw->data;
            rhs_len = cond.rhs_val.raw->size;
        } else {
            auto rhs_col = get_col(cols_, cond.rhs_col);
            rhs = record.data + rhs_col->offset;
            rhs_len = rhs_col->len;
        }

        int cmp;
        if (lhs_col->type == TYPE_STRING) {
            std::string left(lhs, strnlen(lhs, lhs_col->len));
            std::string right(rhs, strnlen(rhs, rhs_len));
            cmp = left.compare(right);
        } else {
            cmp = ix_compare(lhs, rhs, lhs_col->type, lhs_col->len);
        }
        return matches_op(cmp, cond.op);
    }
    void seek_match() {
        while (!scan_->is_end()) {
            rid_ = scan_->rid();
            if (fed_conds_.empty()) return;

            auto record = fh_->get_record(rid_, context_);
            bool matched = true;
            for (const auto& cond : fed_conds_) {
                if (!matches_condition(*record, cond)) {
                    matched = false;
                    break;
                }
            }

            if (matched) return;
            scan_->next();
        }
    }
   public:
    SeqScanExecutor(SmManager *sm_manager, std::string tab_name, std::vector<Condition> conds, Context *context) {
        sm_manager_ = sm_manager;
        tab_name_ = std::move(tab_name);
        conds_ = std::move(conds);
        TabMeta &tab = sm_manager_->db_.get_table(tab_name_);
        fh_ = sm_manager_->fhs_.at(tab_name_).get();
        cols_ = tab.cols;
        len_ = cols_.back().offset + cols_.back().len;

        context_ = context;

        fed_conds_ = conds_;
    }

    const std::vector<ColMeta>& cols() const override{
        return cols_;
    }

    size_t tupleLen() const override{
        return len_;
    }

    bool is_end() const override{
        return scan_==nullptr||scan_->is_end();
    }

    void beginTuple() override {
        scan_=std::make_unique<RmScan>(fh_);
        seek_match();
    }

    void nextTuple() override {
        if(is_end()) return   ;
        scan_->next();
        seek_match();
    }

    std::unique_ptr<RmRecord> Next() override {
        return fh_->get_record(rid_,context_);
    }

    Rid &rid() override { return rid_; }
};