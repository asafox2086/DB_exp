/* Copyright (c) 2023 Renmin University of China
RMDB is licensed under Mulan PSL v2.
You can use this software according to the terms and conditions of the Mulan PSL v2.
You may obtain a copy of Mulan PSL v2 at:
        http://license.coscl.org.cn/MulanPSL2
THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND,
EITHER EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT,
MERCHANTABILITY OR FIT FOR A PARTICULAR PURPOSE.
See the Mulan PSL v2 for more details. */

#include "ix_index_handle.h"

#include "ix_scan.h"

/**
 * @brief 在当前node中查找第一个>=target的key_idx
 *
 * @return key_idx，范围为[0,num_key)，如果返回的key_idx=num_key，则表示target大于最后一个key
 * @note 返回key index（同时也是rid index），作为slot no
 */
int IxNodeHandle::lower_bound(const char *target) const {
    return bound_slot(target, file_hdr->col_num_, false, 0);
}

/**
 * @brief 在当前node中查找第一个>target的key_idx
 *
 * @return key_idx，范围为[1,num_key)，如果返回的key_idx=num_key，则表示target大于等于最后一个key
 * @note 注意此处的范围从1开始
 */
int IxNodeHandle::upper_bound(const char *target) const {
    return bound_slot(target, file_hdr->col_num_, true, 1);
}

int IxNodeHandle::bound_slot(const char *key, int column_count, bool strict, int first) const {
    int last = page_hdr->num_key;
    first = std::min(first, last);
    while (first < last) {
        int mid = first + (last - first) / 2;
        int cmp = ix_compare_prefix(get_key(mid), key, file_hdr->col_types_, file_hdr->col_lens_, column_count);
        if (cmp < 0 || (strict && cmp == 0)) first = mid + 1;
        else last = mid;
    }
    return first;
}

/**
 * @brief 用于叶子结点根据key来查找该结点中的键值对
 * 值value作为传出参数，函数返回是否查找成功
 *
 * @param key 目标key
 * @param[out] value 传出参数，目标key对应的Rid
 * @return 目标key是否存在
 */
bool IxNodeHandle::leaf_lookup(const char *key, Rid **value) {
    // Done:
    // 1. 在叶子节点中获取目标key所在位置
    // 2. 判断目标key是否存在
    // 3. 如果存在，获取key对应的Rid，并赋值给传出参数value
    // 提示：可以调用lower_bound()和get_rid()函数。
    int pos=lower_bound(key);
    if(pos==get_size()) return false;

    int cmp=ix_compare(get_key(pos),key,file_hdr->col_types_,file_hdr->col_lens_);
    if(cmp!=0) return false;
    *value=get_rid(pos);
    return true;
}

/**
 * 用于内部结点（非叶子节点）查找目标key所在的孩子结点（子树）
 * @param key 目标key
 * @return page_id_t 目标key所在的孩子节点（子树）的存储页面编号
 */
page_id_t IxNodeHandle::internal_lookup(const char *key) {
    // Done
    // 1. 查找当前非叶子节点中目标key所在孩子节点（子树）的位置
    // 2. 获取该孩子节点（子树）所在页面的编号
    // 3. 返回页面编号
    int child_idx=upper_bound(key)-1;
    return value_at(child_idx);
}

/**
 * @brief 在指定位置插入n个连续的键值对
 * 将key的前n位插入到原来keys中的pos位置；将rid的前n位插入到原来rids中的pos位置
 *
 * @param pos 要插入键值对的位置
 * @param (key, rid) 连续键值对的起始地址，也就是第一个键值对，可以通过(key, rid)来获取n个键值对
 * @param n 键值对数量
 * @note [0,pos)           [pos,num_key)
 *                            key_slot
 *                            /      \
 *                           /        \
 *       [0,pos)     [pos,pos+n)   [pos+n,num_key+n)
 *                      key           key_slot
 */
void IxNodeHandle::insert_pairs(int pos, const char *key, const Rid *rid, int n) {
    // 1. 判断pos的合法性
    // 2. 通过key获取n个连续键值对的key值，并把n个key值插入到pos位置
    // 3. 通过rid获取n个连续键值对的rid值，并把n个rid值插入到pos位置
    // 4. 更新当前节点的键数量
    int size=get_size();
    if(pos<0||pos>size||n<0||n>get_max_size()-size) throw InternalError("Invalid index insertion");
    if(n==0) return ;

    int key_len=file_hdr->col_tot_len_;
    int tail=size-pos;

    // 把原来从 pos 开始的 tail 对键和 Rid 向右挪 n 格
    std::memmove(get_key(pos + n), get_key(pos), tail * key_len);
    std::memmove(get_rid(pos + n), get_rid(pos), tail * sizeof(Rid));

    // 把新的 n 对键和 Rid 填进空出来的位置
    std::memcpy(get_key(pos), key, n * key_len);
    std::memcpy(get_rid(pos), rid, n * sizeof(Rid));

    set_size(size + n);
}

/**
 * @brief 用于在结点中插入单个键值对。
 * 函数返回插入后的键值对数量
 *
 * @param (key, value) 要插入的键值对
 * @return int 键值对数量
 */
int IxNodeHandle::insert(const char *key, const Rid &value) {
    // Done
    // 1. 查找要插入的键值对应该插入到当前节点的哪个位置
    // 2. 如果key重复则不插入
    // 3. 如果key不重复则插入键值对
    // 4. 返回完成插入操作之后的键值对数量
    int pos=lower_bound(key);
    if(pos<get_size()&&ix_compare(get_key(pos),key,file_hdr->col_types_,file_hdr->col_lens_)==0){
        return get_size();
    }
    insert_pair(pos,key,value);
    return get_size();
}

/**
 * @brief 用于在结点中的指定位置删除单个键值对
 *
 * @param pos 要删除键值对的位置
 */
void IxNodeHandle::erase_pair(int pos) {
    // Done
    // 1. 删除该位置的key
    // 2. 删除该位置的rid
    // 3. 更新结点的键值对数量
    int size=get_size();
    if(pos<0||pos>=size) throw InternalError("Invalid index position");

    int tail=size-pos-1;
    if (tail > 0) {
        int key_len = file_hdr->col_tot_len_;
        std::memmove(get_key(pos), get_key(pos + 1), tail * key_len);
        std::memmove(get_rid(pos), get_rid(pos + 1), tail * sizeof(Rid));
    }
    set_size(size - 1);
}

/**
 * @brief 用于在结点中删除指定key的键值对。函数返回删除后的键值对数量
 *
 * @param key 要删除的键值对key值
 * @return 完成删除操作后的键值对数量
 */
int IxNodeHandle::remove(const char *key) {
    // Done
    // 1. 查找要删除键值对的位置
    // 2. 如果要删除的键值对存在，删除键值对
    // 3. 返回完成删除操作后的键值对数量
    int pos = lower_bound(key);
    if (pos < get_size() &&ix_compare(get_key(pos), key, file_hdr->col_types_, file_hdr->col_lens_) == 0) {
        erase_pair(pos);
    }
    return get_size();
}

IxIndexHandle::IxIndexHandle(DiskManager *disk_manager, BufferPoolManager *buffer_pool_manager, int fd)
    : disk_manager_(disk_manager), buffer_pool_manager_(buffer_pool_manager), fd_(fd) {
    alignas(int) char header[PAGE_SIZE];
    disk_manager_->read_page(fd, IX_FILE_HDR_PAGE, header, PAGE_SIZE);
    file_hdr_ = std::make_unique<IxFileHdr>();
    file_hdr_->deserialize(header);

    // 合并后有效页数会减少，但已有磁盘页的编号不会改变。
    struct stat info;
    if (fstat(fd, &info) == -1) throw UnixError();
    disk_manager_->set_fd2pageno(fd, info.st_size / PAGE_SIZE);
}

/**
 * @brief 用于查找指定键所在的叶子结点
 * @param key 要查找的目标key值
 * @param operation 查找到目标键值对后要进行的操作类型
 * @param transaction 事务参数，如果不需要则默认传入nullptr
 * @return [leaf node] and [root_is_latched] 返回目标叶子结点以及根结点是否加锁
 * @note need to Unlatch and unpin the leaf node outside!
 * 注意：用了FindLeafPage之后一定要unlatch叶结点，否则下次latch该结点会堵塞！
 */
std::pair<IxNodeHandle *, bool> IxIndexHandle::find_leaf_page(const char *key, Operation operation,
                                                            Transaction *transaction, bool find_first) {
    // Done
    // 1. 获取根节点
    // 2. 从根节点开始不断向下查找目标key
    // 3. 找到包含该key值的叶子结点停止查找，并返回叶子节点
    if(is_empty()) return {nullptr,false};
    IxNodeHandle *node=fetch_node(file_hdr_->root_page_);
    while(!node->is_leaf_page()){
        page_id_t child_page;
        if(find_first){
            child_page=node->value_at(0);
        }else{
            child_page=node->internal_lookup(key);
        }
        buffer_pool_manager_->unpin_page(node->get_page_id(),false);
        delete node;
        node=fetch_node(child_page);
    }
    return std::make_pair(node, false);
}

/**
 * @brief 用于查找指定键在叶子结点中的对应的值result
 *
 * @param key 查找的目标key值
 * @param result 用于存放结果的容器
 * @param transaction 事务指针
 * @return bool 返回目标键值对是否存在
 */
bool IxIndexHandle::get_value(const char *key, std::vector<Rid> *result, Transaction *transaction) {
    // Done:
    // 1. 获取目标key值所在的叶子结点
    // 2. 在叶子节点中查找目标key值的位置，并读取key对应的rid
    // 3. 把rid存入result参数中
    // 提示：使用完buffer_pool提供的page之后，记得unpin page；记得处理并发的上锁
    std::scoped_lock lock{root_latch_};
    IxNodeHandle *leaf=find_leaf_page(key,Operation::FIND,transaction).first;
    if(leaf==nullptr) return false;
    Rid *rid=nullptr;
    bool found=leaf->leaf_lookup(key,&rid);
    Rid match;
    if (found) match = *rid;
    buffer_pool_manager_->unpin_page(leaf->get_page_id(),false);
    delete leaf;
    if (found) result->push_back(match);
    return found;
}

/**
 * @brief  将传入的一个node拆分(Split)成两个结点，在node的右边生成一个新结点new node
 * @param node 需要拆分的结点
 * @return 拆分得到的new_node
 * @note need to unpin the new node outside
 * 注意：本函数执行完毕后，原node和new node都需要在函数外面进行unpin
 */
IxNodeHandle *IxIndexHandle::split(IxNodeHandle *node) {
    // 1. 将原结点的键值对平均分配，右半部分分裂为新的右兄弟结点
    //    需要初始化新节点的page_hdr内容
    // 2. 如果新的右兄弟结点是叶子结点，更新新旧节点的prev_leaf和next_leaf指针
    //    为新节点分配键值对，更新旧节点的键值对数记录
    // 3. 如果新的右兄弟结点不是叶子结点，更新该结点的所有孩子结点的父节点信息(使用IxIndexHandle::maintain_child())
    IxNodeHandle *right=create_node();
    right->page_hdr->next_free_page_no=IX_NO_PAGE;
    right->page_hdr->is_leaf=node->is_leaf_page();
    right->set_parent_page_no(node->get_parent_page_no());
    right->set_size(0);
    right->set_prev_leaf(IX_NO_PAGE);
    right->set_next_leaf(IX_NO_PAGE);

    int size=node->get_size();
    int mid=size/2;
    right->insert_pairs(0,node->get_key(mid),node->get_rid(mid),size-mid);
    node->set_size(mid);

    if(node->is_leaf_page()){
        //node next     ->    node right next
        IxNodeHandle *next=fetch_node(node->get_next_leaf());
        right->set_prev_leaf(node->get_page_no());
        right->set_next_leaf(next->get_page_no());
        node->set_next_leaf(right->get_page_no());
        next->set_prev_leaf(right->get_page_no());

        buffer_pool_manager_->unpin_page(next->get_page_id(),true);
        delete next;

        if(file_hdr_->last_leaf_==node->get_page_no()){
            file_hdr_->last_leaf_=right->get_page_no();
        }
    }else{
        for (int i = 0; i < right->get_size(); ++i) {
            maintain_child(right, i);
        }
    }
    return right;
}

/**
 * @brief Insert key & value pair into internal page after split
 * 拆分(Split)后，向上找到old_node的父结点
 * 将new_node的第一个key插入到父结点，其位置在 父结点指向old_node的孩子指针 之后
 * 如果插入后>=maxsize，则必须继续拆分父结点，然后在其父结点的父结点再插入，即需要递归
 * 直到找到的old_node为根结点时，结束递归（此时将会新建一个根R，关键字为key，old_node和new_node为其孩子）
 *
 * @param (old_node, new_node) 原结点为old_node，old_node被分裂之后产生了新的右兄弟结点new_node
 * @param key 要插入parent的key
 * @note 一个结点插入了键值对之后需要分裂，分裂后左半部分的键值对保留在原结点，在参数中称为old_node，
 * 右半部分的键值对分裂为新的右兄弟节点，在参数中称为new_node（参考Split函数来理解old_node和new_node）
 * @note 本函数执行完毕后，new node和old node都需要在函数外面进行unpin
 */
void IxIndexHandle::insert_into_parent(IxNodeHandle *old_node, const char *key, IxNodeHandle *new_node,
                                     Transaction *transaction) {
    // Done
    // 1. 分裂前的结点（原结点, old_node）是否为根结点，如果为根结点需要分配新的root
    // 2. 获取原结点（old_node）的父亲结点
    // 3. 获取key对应的rid，并将(key, rid)插入到父亲结点
    // 4. 如果父亲结点仍需要继续分裂，则进行递归插入
    // 提示：记得unpin page
    if(old_node->is_root_page()){
        IxNodeHandle *root=create_node();
        root->page_hdr->next_free_page_no=IX_NO_PAGE;
        root->page_hdr->is_leaf=false;
        root->set_parent_page_no(IX_NO_PAGE);
        root->set_size(0);
        root->set_prev_leaf(IX_NO_PAGE);
        root->set_next_leaf(IX_NO_PAGE);

        root->insert_pair(0,old_node->get_key(0),Rid{old_node->get_page_no(),0});
        root->insert_pair(1,key,Rid{new_node->get_page_no(),0});

        old_node->set_parent_page_no(root->get_page_no());
        new_node->set_parent_page_no(root->get_page_no());
        update_root_page_no(root->get_page_no());

        buffer_pool_manager_->unpin_page(root->get_page_id(),true);
        delete root;
        return ;
    }
    IxNodeHandle *parent=fetch_node(old_node->get_parent_page_no());
    int pos=parent->find_child(old_node);
    parent->insert_pair(pos+1,key,Rid{new_node->get_page_no(),0});

    if(parent->get_size()>=parent->get_max_size()){
        IxNodeHandle *right=split(parent);
        insert_into_parent(parent,right->get_key(0),right,transaction);
        buffer_pool_manager_->unpin_page(right->get_page_id(),true);
        delete right;
    }
    buffer_pool_manager_->unpin_page(parent->get_page_id(),true);
    delete parent;
}

/**
 * @brief 将指定键值对插入到B+树中
 * @param (key, value) 要插入的键值对
 * @param transaction 事务指针
 * @return page_id_t 插入到的叶结点的page_no
 */
page_id_t IxIndexHandle::insert_entry(const char *key, const Rid &value, Transaction *transaction) {
    // Done
    // 1. 查找key值应该插入到哪个叶子节点
    // 2. 在该叶子节点中插入键值对
    // 3. 如果结点已满，分裂结点，并把新结点的相关信息插入父节点
    // 提示：记得unpin page；若当前叶子节点是最右叶子节点，则需要更新file_hdr_.last_leaf；记得处理并发的上锁
    std::scoped_lock lock{root_latch_};
    IxNodeHandle *leaf=find_leaf_page(key,Operation::INSERT,transaction).first;
    int old_size=leaf->get_size();
    int new_size=leaf->insert(key,value);
    if (new_size == old_size) {
        buffer_pool_manager_->unpin_page(leaf->get_page_id(), false);
        delete leaf;
        throw RMDBError("Duplicate index key");
    }

    page_id_t result=leaf->get_page_no();
    if(ix_compare(key,leaf->get_key(0),file_hdr_->col_types_, file_hdr_->col_lens_)==0){
        maintain_parent(leaf);
    }
    if(new_size>=leaf->get_max_size()){
        IxNodeHandle *right=split(leaf);
        if (ix_compare(key, right->get_key(0), file_hdr_->col_types_, file_hdr_->col_lens_) >= 0) {
            result = right->get_page_no();
        }
        insert_into_parent(leaf, right->get_key(0), right, transaction);

        buffer_pool_manager_->unpin_page(right->get_page_id(), true);
        delete right;
    }
    buffer_pool_manager_->unpin_page(leaf->get_page_id(),true);
    delete leaf;
    return result;
}

/**
 * @brief 用于删除B+树中含有指定key的键值对
 * @param key 要删除的key值
 * @param transaction 事务指针
 */
bool IxIndexHandle::delete_entry(const char *key, Transaction *transaction) {
    std::scoped_lock lock{root_latch_};
    IxNodeHandle *leaf = find_leaf_page(key, Operation::DELETE, transaction).first;
    if (leaf == nullptr) return false;

    int old_size = leaf->get_size();
    if (leaf->remove(key) == old_size) {
        buffer_pool_manager_->unpin_page(leaf->get_page_id(), false);
        delete leaf;
        return false;
    }

    bool remove_leaf = coalesce_or_redistribute(leaf, transaction);
    finish_node(leaf, remove_leaf);
    return true;
}

/**
 * @brief 用于处理合并和重分配的逻辑，用于删除键值对后调用
 *
 * @param node 执行完删除操作的结点
 * @param transaction 事务指针
 * @param root_is_latched 传出参数：根节点是否上锁，用于并发操作
 * @return 是否需要删除结点
 * @note User needs to first find the sibling of input page.
 * If sibling's size + input page's size >= 2 * page's minsize, then redistribute.
 * Otherwise, merge(Coalesce).
 */
bool IxIndexHandle::coalesce_or_redistribute(IxNodeHandle *node, Transaction *transaction, bool *root_is_latched) {
    // CopyDone
    // 1. 判断node结点是否为根节点
    //    1.1 如果是根节点，需要调用AdjustRoot() 函数来进行处理，返回根节点是否需要被删除
    //    1.2 如果不是根节点，并且不需要执行合并或重分配操作，则直接返回false，否则执行2
    // 2. 获取node结点的父亲结点
    // 3. 寻找node结点的兄弟结点（优先选取前驱结点）
    // 4. 如果node结点和兄弟结点的键值对数量之和，能够支撑两个B+树结点（即node.size+neighbor.size >=
    // NodeMinSize*2)，则只需要重新分配键值对（调用Redistribute函数）
    // 5. 如果不满足上述条件，则需要合并两个结点，将右边的结点合并到左边的结点（调用Coalesce函数）
    if (node->is_root_page()) {
        return adjust_root(node);
    }

    int min_size = node->get_min_size();
    if (node->get_size() >= min_size) {
        maintain_parent(node);
        return false;
    }

    IxNodeHandle *parent = fetch_node(node->get_parent_page_no());
    int index = parent->find_child(node);
    int neighbor_index = (index == 0) ? 1 : index - 1;
    IxNodeHandle *neighbor = fetch_node(parent->value_at(neighbor_index));

    bool remove_node = false;
    bool remove_neighbor = false;
    bool remove_parent = false;
    if (node->get_size() + neighbor->get_size() >= 2 * min_size) {
        redistribute(neighbor, node, parent, index);
    } else {
        // coalesce 会交换传入的指针，让 right 始终指向被合并掉的页。
        IxNodeHandle *left = neighbor;
        IxNodeHandle *right = node;
        remove_parent = coalesce(&left, &right, &parent, index, transaction, root_is_latched);
        remove_node = (right == node);
        remove_neighbor = (right == neighbor);
    }

    finish_node(neighbor, remove_neighbor);
    finish_node(parent, remove_parent);
    return remove_node;  // node 是调用者 pin 的，由调用者归还并按需回收。
}

/**
 * @brief 用于当根结点被删除了一个键值对之后的处理
 * @param old_root_node 原根节点
 * @return bool 根结点是否需要被删除
 * @note size of root page can be less than min size and this method is only called within coalesce_or_redistribute()
 */
bool IxIndexHandle::adjust_root(IxNodeHandle *old_root_node) {
    // Done:
    // 1. 如果old_root_node是内部结点，并且大小为1，则直接把它的孩子更新成新的根结点
    // 2. 如果old_root_node是叶结点，且大小为0，则直接更新root page
    // 3. 除了上述两种情况，不需要进行操作
    if (old_root_node->is_leaf_page() || old_root_node->get_size() != 1) {
        return false;
    }

    page_id_t child_no = old_root_node->remove_and_return_only_child();
    IxNodeHandle *child = fetch_node(child_no);

    child->set_parent_page_no(IX_NO_PAGE);
    update_root_page_no(child_no);

    buffer_pool_manager_->unpin_page(child->get_page_id(), true);
    delete child;
    return true;
}

/**
 * @brief 重新分配node和兄弟结点neighbor_node的键值对
 * Redistribute key & value pairs from one page to its sibling page. If index == 0, move sibling page's first key
 * & value pair into end of input "node", otherwise move sibling page's last key & value pair into head of input "node".
 *
 * @param neighbor_node sibling page of input "node"
 * @param node input from method coalesceOrRedistribute()
 * @param parent the parent of "node" and "neighbor_node"
 * @param index node在parent中的rid_idx
 * @note node是之前刚被删除过一个key的结点
 * index=0，则neighbor是node后继结点，表示：node(left)      neighbor(right)
 * index>0，则neighbor是node前驱结点，表示：neighbor(left)  node(right)
 * 注意更新parent结点的相关kv对
 */
void IxIndexHandle::redistribute(IxNodeHandle *neighbor_node, IxNodeHandle *node, IxNodeHandle *parent, int index) {
    // DONE
    // 1. 通过index判断neighbor_node是否为node的前驱结点
    // 2. 从neighbor_node中移动一个键值对到node结点中
    // 3. 更新父节点中的相关信息，并且修改移动键值对对应孩字结点的父结点信息（maintain_child函数）
    // 注意：neighbor_node的位置不同，需要移动的键值对不同，需要分类讨论
    if (index == 0) {
        // node 是最左孩子，从右兄弟的开头借一项，追加到 node
        int dest = node->get_size();
        node->insert_pair(dest, neighbor_node->get_key(0), *neighbor_node->get_rid(0));
        neighbor_node->erase_pair(0);
        maintain_child(node, dest);

        parent->set_key(0, node->get_key(0));
        parent->set_key(1, neighbor_node->get_key(0));
        maintain_parent(parent);
    } else {
        // 从左兄弟的末尾借一项，插到 node 开头
        int last = neighbor_node->get_size() - 1;
        node->insert_pair(0, neighbor_node->get_key(last), *neighbor_node->get_rid(last));
        neighbor_node->erase_pair(last);
        maintain_child(node, 0);

        parent->set_key(index, node->get_key(0));
    }
}

/**
 * @brief 合并(Coalesce)函数是将node和其直接前驱进行合并，也就是和它左边的neighbor_node进行合并；
 * 假设node一定在右边。如果上层传入的index=0，说明node在左边，那么交换node和neighbor_node，保证node在右边；合并到左结点，实际上就是删除了右结点；
 * Move all the key & value pairs from one page to its sibling page, and notify buffer pool manager to delete this page.
 * Parent page must be adjusted to take info of deletion into account. Remember to deal with coalesce or redistribute
 * recursively if necessary.
 *
 * @param neighbor_node sibling page of input "node" (neighbor_node是node的前结点)
 * @param node input from method coalesceOrRedistribute() (node结点是需要被删除的)
 * @param parent parent page of input "node"
 * @param index node在parent中的rid_idx
 * @return true means parent node should be deleted, false means no deletion happend
 * @note Assume that *neighbor_node is the left sibling of *node (neighbor -> node)
 */
bool IxIndexHandle::coalesce(IxNodeHandle **neighbor_node, IxNodeHandle **node, IxNodeHandle **parent, int index,
                             Transaction *transaction, bool *root_is_latched) {
    // CopyDone
    // 1. 用index判断neighbor_node是否为node的前驱结点，若不是则交换两个结点，让neighbor_node作为左结点，node作为右结点
    // 2. 把node结点的键值对移动到neighbor_node中，并更新node结点孩子结点的父节点信息（调用maintain_child函数）
    // 3. 释放和删除node结点，并删除parent中node结点的信息，返回parent是否需要被删除
    // 提示：如果是叶子结点且为最右叶子结点，需要更新file_hdr_.last_leaf
    // 统一成 neighbor_node 指向左页，node 指向右页
    if (index == 0) {
        std::swap(*neighbor_node, *node);
        index = 1;
    }

    IxNodeHandle *left = *neighbor_node;
    IxNodeHandle *right = *node;
    int old_size = left->get_size();

    left->insert_pairs(old_size, right->get_key(0), right->get_rid(0),
                    right->get_size());

    if (left->is_leaf_page()) {
        erase_leaf(right);
        if (file_hdr_->last_leaf_ == right->get_page_no()) {
            file_hdr_->last_leaf_ = left->get_page_no();
        }
    } else {
        for (int i = old_size; i < left->get_size(); ++i) {
            maintain_child(left, i);
        }
    }

    (*parent)->erase_pair(index);
    (*parent)->set_key(index - 1, left->get_key(0));
    if (index == 1) {
        maintain_parent(*parent);
    }

    return coalesce_or_redistribute(*parent, transaction, root_is_latched);
}

/**
 * @brief 这里把iid转换成了rid，即iid的slot_no作为node的rid_idx(key_idx)
 * node其实就是把slot_no作为键值对数组的下标
 * 换而言之，每个iid对应的索引槽存了一对(key,rid)，指向了(要建立索引的属性首地址,插入/删除记录的位置)
 *
 * @param iid
 * @return Rid
 * @note iid和rid存的不是一个东西，rid是上层传过来的记录位置，iid是索引内部生成的索引槽位置
 */
Rid IxIndexHandle::get_rid(const Iid &iid) const {
    std::scoped_lock lock{root_latch_};
    IxNodeHandle *node = fetch_node(iid.page_no);
    if (iid.slot_no < 0 || iid.slot_no >= node->get_size()) {
        buffer_pool_manager_->unpin_page(node->get_page_id(), false);
        delete node;
        throw IndexEntryNotFoundError();
    }
    Rid rid = *node->get_rid(iid.slot_no);
    buffer_pool_manager_->unpin_page(node->get_page_id(), false);
    delete node;
    return rid;
}

/**
 * @brief 找到整棵树中第一个大于等于 key 的位置
 *
 * @param key
 * @return Iid
 * @note 上层传入的key本来是int类型，通过(const char *)&key进行了转换
 * 可用*(int *)key转换回去
 */
Iid IxIndexHandle::lower_bound(const char *key) {

    return prefix_bound(key, file_hdr_->col_num_, false);
}

/**
 * @brief 找到整棵树中第一个严格大于 key 的位置
 *
 * @param key
 * @return Iid
 */
Iid IxIndexHandle::upper_bound(const char *key) {
    
    return prefix_bound(key, file_hdr_->col_num_, true);
}

Iid IxIndexHandle::prefix_bound(const char *key, int column_count, bool strict) {
    std::scoped_lock lock{root_latch_};
    IxNodeHandle *node = fetch_node(file_hdr_->root_page_);
    while (!node->is_leaf_page()) {
        // 同一前缀可能跨多页。下界找首个相等分界的左侧，严格上界跳过全部相等分界。
        int child = node->bound_slot(key, column_count, strict, 1) - 1;
        page_id_t child_page = node->value_at(child);
        buffer_pool_manager_->unpin_page(node->get_page_id(), false);
        delete node;
        node = fetch_node(child_page);
    }
    int slot = node->bound_slot(key, column_count, strict, 0);
    Iid bound{node->get_page_no(), slot};
    if (slot == node->get_size() && bound.page_no != file_hdr_->last_leaf_) {
        bound = {node->get_next_leaf(), 0};
    }
    buffer_pool_manager_->unpin_page(node->get_page_id(), false);
    delete node;
    return bound;
}

/**
 * @brief 指向最后一个叶子的最后一个结点的后一个
 * 用处在于可以作为IxScan的最后一个
 *
 * @return Iid
 */
Iid IxIndexHandle::leaf_end() const {
    std::scoped_lock lock{root_latch_};
    IxNodeHandle *node = fetch_node(file_hdr_->last_leaf_);
    Iid iid = {.page_no = file_hdr_->last_leaf_, .slot_no = node->get_size()};
    buffer_pool_manager_->unpin_page(node->get_page_id(), false);  // unpin it!
    delete node;
    return iid;
}

/**
 * @brief 指向第一个叶子的第一个结点
 * 用处在于可以作为IxScan的第一个
 *
 * @return Iid
 */
Iid IxIndexHandle::leaf_begin() const {
    std::scoped_lock lock{root_latch_};
    Iid iid = {.page_no = file_hdr_->first_leaf_, .slot_no = 0};
    return iid;
}

/**
 * @brief 获取一个指定结点
 *
 * @param page_no
 * @return IxNodeHandle*
 * @note pin the page, remember to unpin it outside!
 */
IxNodeHandle *IxIndexHandle::fetch_node(int page_no) const {
    Page *page = buffer_pool_manager_->fetch_page(PageId{fd_, page_no});
    if (page == nullptr) throw InternalError("Index buffer pool is full");
    return new IxNodeHandle(file_hdr_.get(), page);
}

/**
 * @brief 创建一个新结点
 *
 * @return IxNodeHandle*
 * @note pin the page, remember to unpin it outside!
 * 注意：对于Index的处理是，删除某个页面后，认为该被删除的页面是free_page
 * 而first_free_page实际上就是最新被删除的页面，初始为IX_NO_PAGE
 * 在最开始插入时，一直是create node，那么first_page_no一直没变，一直是IX_NO_PAGE
 * 与Record的处理不同，Record将未插入满的记录页认为是free_page
 */
IxNodeHandle *IxIndexHandle::create_node() {
    if (file_hdr_->first_free_page_no_ != IX_NO_PAGE) {
        IxNodeHandle *node = fetch_node(file_hdr_->first_free_page_no_);
        file_hdr_->first_free_page_no_ = node->page_hdr->next_free_page_no;
        ++file_hdr_->num_pages_;
        return node;
    }
    PageId id{fd_, INVALID_PAGE_ID};
    Page *page = buffer_pool_manager_->new_page(&id);
    if (page == nullptr) throw InternalError("Index buffer pool is full");
    ++file_hdr_->num_pages_;
    return new IxNodeHandle(file_hdr_.get(), page);
}

/**
 * @brief 从node开始更新其父节点的第一个key，一直向上更新直到根节点
 *
 * @param node
 */
void IxIndexHandle::maintain_parent(IxNodeHandle *node) {
    if (node->is_root_page()) return;
    IxNodeHandle *parent = fetch_node(node->get_parent_page_no());
    int slot = parent->find_child(node);
    bool changed = std::memcmp(parent->get_key(slot), node->get_key(0), file_hdr_->col_tot_len_) != 0;
    if (changed) {
        parent->set_key(slot, node->get_key(0));
        if (slot == 0) maintain_parent(parent);
    }
    buffer_pool_manager_->unpin_page(parent->get_page_id(), changed);
    delete parent;
}

/**
 * @brief 要删除leaf之前调用此函数，更新leaf前驱结点的next指针和后继结点的prev指针
 *
 * @param leaf 要删除的leaf
 */
void IxIndexHandle::erase_leaf(IxNodeHandle *leaf) {
    assert(leaf->is_leaf_page());

    IxNodeHandle *prev = fetch_node(leaf->get_prev_leaf());
    prev->set_next_leaf(leaf->get_next_leaf());
    buffer_pool_manager_->unpin_page(prev->get_page_id(), true);
    delete prev;

    IxNodeHandle *next = fetch_node(leaf->get_next_leaf());
    next->set_prev_leaf(leaf->get_prev_leaf());  // 注意此处是SetPrevLeaf()
    buffer_pool_manager_->unpin_page(next->get_page_id(), true);
    delete next;
}

/**
 * @brief 删除node时，更新file_hdr_.num_pages
 *
 * @param node
 */
void IxIndexHandle::release_node_handle(IxNodeHandle &node) {
    node.page_hdr->next_free_page_no = file_hdr_->first_free_page_no_;
    file_hdr_->first_free_page_no_ = node.get_page_no();
    --file_hdr_->num_pages_;
}

/**
 * @brief 将node的第child_idx个孩子结点的父节点置为node
 */
void IxIndexHandle::maintain_child(IxNodeHandle *node, int child_idx) {
    if (!node->is_leaf_page()) {
        //  Current node is inner node, load its child and set its parent to current node
        int child_page_no = node->value_at(child_idx);
        IxNodeHandle *child = fetch_node(child_page_no);
        child->set_parent_page_no(node->get_page_no());
        buffer_pool_manager_->unpin_page(child->get_page_id(), true);
        delete child;
    }
}

void IxIndexHandle::finish_node(IxNodeHandle *node, bool remove) {
    PageId id = node->get_page_id();
    if (remove) release_node_handle(*node);
    buffer_pool_manager_->unpin_page(id, true);
    if (remove) buffer_pool_manager_->delete_page(id);
    delete node;
}
