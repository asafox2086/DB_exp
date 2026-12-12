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

#include "executor_seq_scan.h"

class IndexScanExecutor : public SeqScanExecutor {
    IndexMeta index_;
    IxIndexHandle *ih_;

    struct Limit {
        const char *value = nullptr;
        bool inclusive = true;

        void tighten(const char *candidate, bool include, const ColMeta &col, bool lower) {
            int cmp = value ? ix_compare(candidate, value, col.type, col.len) : 0;
            if (value == nullptr || (lower ? cmp > 0 : cmp < 0)) {
                value = candidate;
                inclusive = include;
            } else if (cmp == 0 && !include) {
                inclusive = false;
            }
        }
    };

    Iid endpoint(const std::vector<char> &prefix, int count, const Limit &limit, int col_len, bool lower) {
        if (limit.value) {
            std::vector<char> key = prefix;
            key.insert(key.end(), limit.value, limit.value + col_len);
            // 开区间的下界或闭区间的上界要跳过和 key 相等的所有项。
            bool strict = lower ? !limit.inclusive : limit.inclusive;
            return ih_->prefix_bound(key.data(), count + 1, strict);
        }
        if (count > 0) return ih_->prefix_bound(prefix.data(), count, !lower);
        return lower ? ih_->leaf_begin() : ih_->leaf_end();
    }

   public:
    IndexScanExecutor(SmManager *sm_manager, std::string tab_name, std::vector<Condition> conds,
                      std::vector<std::string> index_cols, Context *context)
        : SeqScanExecutor(sm_manager, std::move(tab_name), std::move(conds), context) {
        index_ = *sm_manager->db_.get_table(tab_name_).get_index_meta(index_cols);
        auto filename = sm_manager->get_ix_manager()->get_index_name(tab_name_, index_cols);
        ih_ = sm_manager->ihs_.at(filename).get();
    }

    void beginTuple() override {
        std::vector<char> prefix;
        int count = 0;
        Limit lower, upper;
        int col_len = 0;
        for (const auto &col : index_.cols) {
            lower = {};
            upper = {};
            col_len = col.len;
            for (const auto &cond : conds_) {
                if (!cond.is_rhs_val || cond.lhs_col.col_name != col.name || cond.lhs_col.tab_name != tab_name_) continue;
                auto op = cond.op;
                const char *value = cond.rhs_val.raw->data;
                if (op == OP_EQ || op == OP_GE || op == OP_GT) lower.tighten(value, op != OP_GT, col, true);
                if (op == OP_EQ || op == OP_LE || op == OP_LT) upper.tighten(value, op != OP_LT, col, false);
            }
            if (!lower.value || !upper.value) break;
            int cmp = ix_compare(lower.value, upper.value, col.type, col.len);
            if (cmp > 0 || (cmp == 0 && (!lower.inclusive || !upper.inclusive))) {
                scan_.reset();
                return;
            }
            if (cmp < 0) break;
            // 两端相等且都包含端点，这一列是等值前缀的一部分。
            prefix.insert(prefix.end(), lower.value, lower.value + col.len);
            ++count;
            lower = {};
            upper = {};
        }
        Iid first = endpoint(prefix, count, lower, col_len, true);
        Iid end = endpoint(prefix, count, upper, col_len, false);
        scan_ = std::make_unique<IxScan>(ih_, first, end, sm_manager_->get_bpm());
        seek_match();
    }
};
