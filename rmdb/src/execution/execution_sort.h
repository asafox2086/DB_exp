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
#include <algorithm>
#include <memory>
#include <vector>

#include "executor_abstract.h"
#include "optimizer/plan.h"

class SortExecutor : public AbstractExecutor {
   private:
    struct SortColumn {
        ColMeta col;
        bool is_desc;
    };

    std::unique_ptr<AbstractExecutor> prev_;
    std::vector<SortColumn> keys_;
    std::vector<std::unique_ptr<RmRecord>> rows_;
    size_t pos_ = 0;
    int limit_;

   public:
    SortExecutor(std::unique_ptr<AbstractExecutor> prev, const std::vector<SortKey> &keys, int limit)
        : prev_(std::move(prev)), limit_(limit) {
        // 提前确定各排序列在输入记录中的位置，比较时直接按偏移量取值。
        for (const auto &key : keys) {
            auto col = get_col(prev_->cols(), key.col);
            keys_.push_back({*col, key.is_desc});
        }
    }

    const std::vector<ColMeta> &cols() const override { return prev_->cols(); }
    size_t tupleLen() const override { return prev_->tupleLen(); }

    void beginTuple() override {
        pos_ = 0;
        rows_.clear();
        if (limit_ == 0) return;

        for (prev_->beginTuple(); !prev_->is_end(); prev_->nextTuple()) {
            rows_.push_back(prev_->Next());
            // 只有 LIMIT 时，读够指定行数即可停止。
            if (keys_.empty() && rows_.size() == static_cast<size_t>(limit_)) break;
        }
        if (keys_.empty()) return;

        std::stable_sort(rows_.begin(), rows_.end(), [this](const auto &left, const auto &right) {
            for (const auto &key : keys_) {
                const auto &col = key.col;
                int cmp = ix_compare(left->data + col.offset, right->data + col.offset, col.type, col.len);
                if (cmp != 0) return key.is_desc ? cmp > 0 : cmp < 0;
            }
            return false;
        });
        if (limit_ >= 0 && rows_.size() > static_cast<size_t>(limit_)) {
            rows_.resize(limit_);
        }
    }

    bool is_end() const override { return pos_ >= rows_.size(); }

    void nextTuple() override {
        if (!is_end()) ++pos_;
    }

    std::unique_ptr<RmRecord> Next() override {
        if (is_end()) return nullptr;
        return std::make_unique<RmRecord>(*rows_[pos_]);
    }

    Rid &rid() override { return _abstract_rid; }
};
