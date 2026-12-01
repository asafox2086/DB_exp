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

class NestedLoopJoinExecutor : public AbstractExecutor {
   private:
    std::unique_ptr<AbstractExecutor> left_;    // 左儿子节点（需要join的表）
    std::unique_ptr<AbstractExecutor> right_;   // 右儿子节点（需要join的表）
    size_t len_;                                // join后获得的每条记录的长度
    std::vector<ColMeta> cols_;                 // join后获得的记录的字段

    std::vector<Condition> fed_conds_;          // join条件
    bool isend;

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

    bool matches_current(){
        if(fed_conds_.empty()) return true;
        auto record=Next();
        for(const auto &cond:fed_conds_){
            if(!matches_condition(*record,cond)) return false;
        }
        return true;
    }

   public:
    NestedLoopJoinExecutor(std::unique_ptr<AbstractExecutor> left, std::unique_ptr<AbstractExecutor> right, 
                            std::vector<Condition> conds) {
        left_ = std::move(left);
        right_ = std::move(right);
        len_ = left_->tupleLen() + right_->tupleLen();
        cols_ = left_->cols();
        auto right_cols = right_->cols();
        for (auto &col : right_cols) {
            col.offset += left_->tupleLen();
        }

        cols_.insert(cols_.end(), right_cols.begin(), right_cols.end());
        isend = false;
        fed_conds_ = std::move(conds);

    }

    void beginTuple() override {
        left_->beginTuple();
        right_->beginTuple();
        isend=left_->is_end()||right_->is_end();
        if(!isend&&!matches_current()) nextTuple();
    }

    void nextTuple() override {
        while(!isend){
            right_->nextTuple();
            if(right_->is_end()){
                left_->nextTuple();
                isend=left_->is_end();
                if(isend) return;
                right_->beginTuple();    
            }
            if(matches_current()) return;
        }
    }

    std::unique_ptr<RmRecord> Next() override {
        auto left_rec=left_->Next();
        auto right_rec=right_->Next();
        auto result=std::make_unique<RmRecord>(len_);
        std::memcpy(result->data,left_rec->data,left_rec->size);
        std::memcpy(result->data+left_rec->size,right_rec->data,right_rec->size);
        return result;
    }

    bool is_end() const override {
        return isend;
    }

    const std::vector<ColMeta>& cols() const override {
        return cols_;
    }

    size_t tupleLen() const override {
        return len_;
    }

    Rid &rid() override { return _abstract_rid; }
};