/* Copyright (c) 2023 Renmin University of China
RMDB is licensed under Mulan PSL v2.
You can use this software according to the terms and conditions of the Mulan PSL v2.
You may obtain a copy of Mulan PSL v2 at:
        http://license.coscl.org.cn/MulanPSL2
THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND,
EITHER EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT,
MERCHANTABILITY OR FIT FOR A PARTICULAR PURPOSE.
See the Mulan PSL v2 for more details. */

#include "transaction_manager.h"
#include "record/rm_file_handle.h"
#include "system/sm_manager.h"
#include "execution/index_changes.h"
std::unordered_map<txn_id_t, Transaction *> TransactionManager::txn_map = {};

/**
 * @description: 事务的开始方法
 * @return {Transaction*} 开始事务的指针
 * @param {Transaction*} txn 事务指针，空指针代表需要创建新事务，否则开始已有事务
 * @param {LogManager*} log_manager 日志管理器指针
 */
Transaction * TransactionManager::begin(Transaction* txn, LogManager* log_manager) {
    // Done:
    // 1. 判断传入事务参数是否为空指针
    // 2. 如果为空指针，创建新事务
    // 3. 把开始事务加入到全局事务表中
    // 4. 返回当前事务指针
    if(txn==nullptr) txn=new Transaction(next_txn_id_++);
    txn->set_start_ts(next_timestamp_++);
    std::scoped_lock lock{latch_};
    txn_map[txn->get_transaction_id()]=txn;
    return txn;
}



/**
 * @description: 事务的提交方法
 * @param {Transaction*} txn 需要提交的事务
 * @param {LogManager*} log_manager 日志管理器指针
 */
void TransactionManager::commit(Transaction* txn, LogManager* log_manager) {
    // DONE:
    // 1. 如果存在未提交的写操作，提交所有的写操作
    // 2. 释放所有锁
    // 3. 释放事务相关资源，eg.锁集
    // 4. 把事务日志刷入磁盘中
    // 5. 更新事务状态
    auto write_set=txn->get_write_set();
    for(auto record:*write_set){
        delete record;
    }
    write_set->clear();

    auto locks=*txn->get_lock_set();
    for(const auto &id:locks) lock_manager_->unlock(txn,id);
    txn->get_lock_set()->clear();
    txn->set_state(TransactionState::COMMITTED);
}

/**
 * @description: 事务的终止（回滚）方法
 * @param {Transaction *} txn 需要回滚的事务
 * @param {LogManager} *log_manager 日志管理器指针
 */
void TransactionManager::abort(Transaction * txn, LogManager *log_manager) {
    // Done:
    // 1. 回滚所有写操作
    // 2. 释放所有锁
    // 3. 清空事务相关资源，eg.锁集
    // 4. 把事务日志刷入磁盘中
    // 5. 更新事务状态
    auto writes = txn->get_write_set();
    Context ctx(lock_manager_, log_manager, txn);

    while(!writes->empty()){
        auto w = writes->back();

        auto &name = w->GetTableName();
        auto rid = w->GetRid();
        auto fh = sm_manager_->fhs_.at(name).get();
        auto &tab = sm_manager_->db_.get_table(name);

        IndexChanges indexes(&ctx);

        if(w->GetWriteType() == WType::INSERT_TUPLE){
            // 撤销插入
            auto cur = fh->get_record(rid, &ctx);
            indexes.stage(*sm_manager_, tab, rid, cur->data, nullptr);
            indexes.apply();
            fh->delete_record(rid, &ctx);
        }
        else if(w->GetWriteType() == WType::DELETE_TUPLE){
            // 撤销删除
            auto old=w->GetRecord().data;
            indexes.stage(*sm_manager_,tab,rid,nullptr,old);
            indexes.apply();
            fh->insert_record(rid,old);
        }
        else{
            // 撤销更新
            auto old=w->GetRecord().data;
            auto cur=fh->get_record(rid,&ctx);
            indexes.stage(*sm_manager_,tab,rid,cur->data,old);
            indexes.apply();
            fh->update_record(rid,old,&ctx);
        }

        writes->pop_back();
        delete w;
    }
    auto locks=*txn->get_lock_set();
    for(const auto &id:locks) lock_manager_->unlock(txn,id);
    txn->get_lock_set()->clear();
    txn->set_state(TransactionState::ABORTED);
}