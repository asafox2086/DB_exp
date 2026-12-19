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
#include <string_view>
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

    struct JoinCondition {
        ColMeta lhs, rhs;
        CompOp op;
    };
    std::vector<JoinCondition> conds_;

    static constexpr size_t BLOCK_SIZE = 1024 * 1024;  // 左表缓冲区 1 MiB
    std::vector<char> block_;
    size_t left_len_;
    size_t used_ = 0;  // 块中有效字节数
    size_t pos_ = 0;   // 当前左记录在块中的偏移
    std::unique_ptr<RmRecord> right_rec_;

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

    bool matches_current() const {
        for (const auto &cond : conds_) {
            const char *lhs = block_.data() + pos_ + cond.lhs.offset;
            const char *rhs = right_rec_->data + cond.rhs.offset;
            int cmp;
            if (cond.lhs.type == TYPE_STRING) {
                std::string_view left(lhs, strnlen(lhs, cond.lhs.len));
                std::string_view right(rhs, strnlen(rhs, cond.rhs.len));
                cmp = left.compare(right);
            } else {
                cmp = ix_compare(lhs, rhs, cond.lhs.type, cond.lhs.len);
            }
            if (!matches_op(cmp, cond.op)) return false;
        }
        return true;
    }

    // 每装入一块左表记录，才从头扫描一次右表。
    void load_block() {
        pos_ = used_ = 0;
        right_rec_.reset();
        while (!left_->is_end() && used_ + left_len_ <= block_.size()) {
            auto row = left_->Next();
            std::memcpy(block_.data() + used_, row->data, left_len_);
            used_ += left_len_;
            left_->nextTuple();
        }
        if (used_ == 0) return;
        right_->beginTuple();
        if (!right_->is_end()) right_rec_ = right_->Next();
    }

    void seek_match() {
        while (right_rec_) {
            // 当前右记录和块内所有左记录逐一比较。
            while (pos_ < used_) {
                if (matches_current()) return;
                pos_ += left_len_;
            }
            right_->nextTuple();
            if (right_->is_end()) {
                load_block();
            } else {
                pos_ = 0;
                right_rec_ = right_->Next();
            }
        }
    }

   public:
    NestedLoopJoinExecutor(std::unique_ptr<AbstractExecutor> left, std::unique_ptr<AbstractExecutor> right, 
                            std::vector<Condition> conds) {
        left_ = std::move(left);
        right_ = std::move(right);
        left_len_ = left_->tupleLen();
        block_.resize(std::max(BLOCK_SIZE, left_len_));
        len_ = left_len_ + right_->tupleLen();
        cols_ = left_->cols();
        auto right_cols = right_->cols();
        for (auto &col : right_cols) {
            col.offset += left_len_;
        }

        cols_.insert(cols_.end(), right_cols.begin(), right_cols.end());
        // 单表条件已下推，连接条件只需在两侧各定位一次列。
        for (const auto &cond : conds) {
            conds_.push_back({*get_col(left_->cols(), cond.lhs_col),
                              *get_col(right_->cols(), cond.rhs_col), cond.op});
        }
    }

    void beginTuple() override {
        left_->beginTuple();
        load_block();
        seek_match();
    }

    void nextTuple() override {
        if (is_end()) return;
        pos_ += left_len_;
        seek_match();
    }

    std::unique_ptr<RmRecord> Next() override {
        if (is_end()) return nullptr;
        auto result = std::make_unique<RmRecord>(len_);
        std::memcpy(result->data, block_.data() + pos_, left_len_);
        std::memcpy(result->data + left_len_, right_rec_->data, right_rec_->size);
        return result;
    }

    bool is_end() const override {
        return !right_rec_;
    }

    const std::vector<ColMeta>& cols() const override {
        return cols_;
    }

    size_t tupleLen() const override {
        return len_;
    }

    Rid &rid() override { return _abstract_rid; }
};
