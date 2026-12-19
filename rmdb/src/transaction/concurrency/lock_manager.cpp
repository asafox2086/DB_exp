/* Copyright (c) 2023 Renmin University of China
RMDB is licensed under Mulan PSL v2.
You can use this software according to the terms and conditions of the Mulan PSL v2.
You may obtain a copy of Mulan PSL v2 at:
        http://license.coscl.org.cn/MulanPSL2
THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND,
EITHER EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT,
MERCHANTABILITY OR FIT FOR A PARTICULAR PURPOSE.
See the Mulan PSL v2 for more details. */

#include "lock_manager.h"

/**
 * @description: 申请行级共享锁
 * @return {bool} 加锁是否成功
 * @param {Transaction*} txn 要申请锁的事务对象指针
 * @param {Rid&} rid 加锁的目标记录ID 记录所在的表的fd
 * @param {int} tab_fd
 */
bool LockManager::lock_shared_on_record(Transaction* txn, const Rid& rid, int tab_fd) {
    
    return true;
}

/**
 * @description: 申请行级排他锁
 * @return {bool} 加锁是否成功
 * @param {Transaction*} txn 要申请锁的事务对象指针
 * @param {Rid&} rid 加锁的目标记录ID
 * @param {int} tab_fd 记录所在的表的fd
 */
bool LockManager::lock_exclusive_on_record(Transaction* txn, const Rid& rid, int tab_fd) {

    return true;
}

/**
 * @description: 申请表级读锁
 * @return {bool} 返回加锁是否成功
 * @param {Transaction*} txn 要申请锁的事务对象指针
 * @param {int} tab_fd 目标表的fd
 */
bool LockManager::lock_shared_on_table(Transaction* txn, int tab_fd) {
    std::scoped_lock lock{latch_};

    LockDataId id(tab_fd,LockDataType::TABLE);
    auto &queue=lock_table_[id];
    auto txn_id=txn->get_transaction_id();
    for(auto &req:queue.request_queue_){
        if(req.txn_id_==txn_id) {//自己有了
            return true;
        }
        if(req.lock_mode_==LockMode::EXLUCSIVE){
            throw TransactionAbortException(
                txn_id, AbortReason::DEADLOCK_PREVENTION);  
        }

    }
    
    queue.request_queue_.emplace_back(txn_id,LockMode::SHARED);
    queue.request_queue_.back().granted_=true;    
    queue.group_lock_mode_=GroupLockMode::S;
    txn->get_lock_set()->insert(id);
    txn->set_state(TransactionState::GROWING);
    return true;
}

/**
 * @description: 申请表级写锁
 * @return {bool} 返回加锁是否成功
 * @param {Transaction*} txn 要申请锁的事务对象指针
 * @param {int} tab_fd 目标表的fd
 */
bool LockManager::lock_exclusive_on_table(Transaction* txn, int tab_fd) {
    std::scoped_lock lock{latch_};

    LockDataId id(tab_fd,LockDataType::TABLE);
    auto &queue=lock_table_[id];
    auto txn_id=txn->get_transaction_id();
    for(auto &req:queue.request_queue_){
        if(req.txn_id_!=txn_id) {//别人有了
            throw TransactionAbortException(
                txn_id, AbortReason::DEADLOCK_PREVENTION);  
        }
    }
    
    queue.request_queue_.clear();
    queue.request_queue_.emplace_back(txn_id,LockMode::EXLUCSIVE);
    queue.request_queue_.back().granted_=true;
    queue.group_lock_mode_=GroupLockMode::X;
    txn->get_lock_set()->insert(id);
    txn->set_state(TransactionState::GROWING);
    return true;
}

/**
 * @description: 申请表级意向读锁
 * @return {bool} 返回加锁是否成功
 * @param {Transaction*} txn 要申请锁的事务对象指针
 * @param {int} tab_fd 目标表的fd
 */
bool LockManager::lock_IS_on_table(Transaction* txn, int tab_fd) {
    
    return true;
}

/**
 * @description: 申请表级意向写锁
 * @return {bool} 返回加锁是否成功
 * @param {Transaction*} txn 要申请锁的事务对象指针
 * @param {int} tab_fd 目标表的fd
 */
bool LockManager::lock_IX_on_table(Transaction* txn, int tab_fd) {
    
    return true;
}

/**
 * @description: 释放锁
 * @return {bool} 返回解锁是否成功
 * @param {Transaction*} txn 要释放锁的事务对象指针
 * @param {LockDataId} lock_data_id 要释放的锁ID
 */
bool LockManager::unlock(Transaction* txn, LockDataId lock_data_id) {
    std::scoped_lock lock{latch_};

    bool flag=false;
    auto &queue=lock_table_[lock_data_id];
    auto txn_id=txn->get_transaction_id();
    for(auto it=queue.request_queue_.begin();it!=queue.request_queue_.end();it++){
        if(it->txn_id_==txn_id){
            queue.request_queue_.erase(it);
            flag=true;
            break;
        }
    }
    if(!flag) return false;
    if(queue.request_queue_.empty()) lock_table_.erase(lock_data_id);
    txn->get_lock_set()->erase(lock_data_id);
    txn->set_state(TransactionState::SHRINKING);
    return true;
}