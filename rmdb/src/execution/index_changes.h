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

#include "system/sm_manager.h"

// 一条语句可能影响多行、多个唯一索引。保留旧键，遇到重复新键时恢复整批变更。
class IndexChanges {
    struct Entry {
        IxIndexHandle *index;
        std::vector<char> key;
        Rid rid;
    };

    Transaction *txn_;
    std::vector<Entry> removed_;
    std::vector<Entry> added_;
    size_t num_removed_ = 0;
    size_t num_added_ = 0;

public:
    explicit IndexChanges(Context *context) : txn_(context ? context->txn_ : nullptr) {}

    void stage(SmManager &sm, const TabMeta &tab, Rid rid, const char *before, const char *after) {
        for (const auto &meta : tab.indexes) {
            auto old_key = before ? meta.make_key(before) : std::vector<char>{};
            auto new_key = after ? meta.make_key(after) : std::vector<char>{};
            if (before && after && old_key == new_key) continue;

            auto name = sm.get_ix_manager()->get_index_name(tab.name, meta.cols);
            auto *index = sm.ihs_.at(name).get();
            if (before) removed_.push_back({index, std::move(old_key), rid});
            if (after) added_.push_back({index, std::move(new_key), rid});
        }
    }

    void apply() {
        try {
            for (const auto &entry : removed_) {
                if (!entry.index->delete_entry(entry.key.data(), txn_)) throw IndexEntryNotFoundError();
                ++num_removed_;
            }
            for (const auto &entry : added_) {
                entry.index->insert_entry(entry.key.data(), entry.rid, txn_);
                ++num_added_;
            }
        } catch (...) {
            undo();
            throw;
        }
    }

    void undo() {
        while (num_added_ > 0) {
            const auto &entry = added_[--num_added_];
            entry.index->delete_entry(entry.key.data(), txn_);
        }
        while (num_removed_ > 0) {
            const auto &entry = removed_[--num_removed_];
            entry.index->insert_entry(entry.key.data(), entry.rid, txn_);
        }
    }
};
