/* Copyright (c) 2023 Renmin University of China
RMDB is licensed under Mulan PSL v2.
You can use this software according to the terms and conditions of the Mulan PSL v2.
You may obtain a copy of Mulan PSL v2 at:
        http://license.coscl.org.cn/MulanPSL2
THIS SOFTWARE IS PROVIDED ON AN "AS IS" BASIS, WITHOUT WARRANTIES OF ANY KIND,
EITHER EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO NON-INFRINGEMENT,
MERCHANTABILITY OR FIT FOR A PARTICULAR PURPOSE.
See the Mulan PSL v2 for more details. */

#include "execution_manager.h"

#include "executor_delete.h"
#include "executor_index_scan.h"
#include "executor_insert.h"
#include "executor_nestedloop_join.h"
#include "executor_projection.h"
#include "executor_seq_scan.h"
#include "executor_update.h"
#include "index/ix.h"
#include "record_printer.h"

const char *help_info = "Supported SQL syntax:\n"
                   "  command ;\n"
                   "command:\n"
                   "  CREATE TABLE table_name (column_name type [, column_name type ...])\n"
                   "  DROP TABLE table_name\n"
                   "  CREATE INDEX table_name (column_name)\n"
                   "  DROP INDEX table_name (column_name)\n"
                   "  INSERT INTO table_name VALUES (value [, value ...])\n"
                   "  DELETE FROM table_name [WHERE where_clause]\n"
                   "  UPDATE table_name SET column_name = value [, column_name = value ...] [WHERE where_clause]\n"
                   "  SELECT selector FROM table_name [WHERE where_clause]\n"
                   "type:\n"
                   "  {INT | FLOAT | CHAR(n)}\n"
                   "where_clause:\n"
                   "  condition [AND condition ...]\n"
                   "condition:\n"
                   "  column op {column | value}\n"
                   "column:\n"
                   "  [table_name.]column_name\n"
                   "op:\n"
                   "  {= | <> | < | > | <= | >=}\n"
                   "selector:\n"
                   "  {* | column [, column ...]}\n";

// 主要负责执行DDL语句
void QlManager::run_mutli_query(std::shared_ptr<Plan> plan, Context *context){
    if (auto x = std::dynamic_pointer_cast<DDLPlan>(plan)) {
        switch(x->tag) {
            case T_CreateTable:
            {
                sm_manager_->create_table(x->tab_name_, x->cols_, context);
                break;
            }
            case T_DropTable:
            {
                sm_manager_->drop_table(x->tab_name_, context);
                break;
            }
            case T_CreateIndex:
            {
                sm_manager_->create_index(x->tab_name_, x->tab_col_names_, context);
                break;
            }
            case T_DropIndex:
            {
                sm_manager_->drop_index(x->tab_name_, x->tab_col_names_, context);
                break;
            }
            default:
                throw InternalError("Unexpected field type");
                break;  
        }
    }
}

// 执行help; show tables; desc table; begin; commit; abort;语句
void QlManager::run_cmd_utility(std::shared_ptr<Plan> plan, txn_id_t *txn_id, Context *context) {
    if (auto x = std::dynamic_pointer_cast<OtherPlan>(plan)) {
        switch(x->tag) {
            case T_Help:
            {
                memcpy(context->data_send_ + *(context->offset_), help_info, strlen(help_info));
                *(context->offset_) = strlen(help_info);
                break;
            }
            case T_ShowIndex:
                sm_manager_->show_index(x->tab_name_, context);
                break;
            case T_ShowTable:
            {
                sm_manager_->show_tables(context);
                break;
            }
            case T_DescTable:
            {
                sm_manager_->desc_table(x->tab_name_, context);
                break;
            }
            case T_Transaction_begin:
            {
                // 显示开启一个事务
                context->txn_->set_txn_mode(true);
                break;
            }  
            case T_Transaction_commit:
            {
                context->txn_ = txn_mgr_->get_transaction(*txn_id);
                txn_mgr_->commit(context->txn_, context->log_mgr_);
                break;
            }    
            case T_Transaction_rollback:
            {
                context->txn_ = txn_mgr_->get_transaction(*txn_id);
                txn_mgr_->abort(context->txn_, context->log_mgr_);
                break;
            }    
            case T_Transaction_abort:
            {
                context->txn_ = txn_mgr_->get_transaction(*txn_id);
                txn_mgr_->abort(context->txn_, context->log_mgr_);
                break;
            }     
            default:
                throw InternalError("Unexpected field type");
                break;                        
        }

    }
}

// 执行select语句，select语句的输出除了需要返回客户端外，还需要写入output.txt文件中
void QlManager::select_from(std::unique_ptr<AbstractExecutor> executorTreeRoot, std::vector<TabCol> sel_cols, 
                            Context *context) {
    std::vector<std::string> captions;
    captions.reserve(sel_cols.size());
    for (auto &sel_col : sel_cols) {
        captions.push_back(sel_col.col_name);
    }

    // Print header into buffer
    RecordPrinter rec_printer(sel_cols.size());
    rec_printer.print_separator(context);
    rec_printer.print_record(captions, context);
    rec_printer.print_separator(context);
    // print header into file
    std::fstream outfile;
    outfile.open("output.txt", std::ios::out | std::ios::app);
    outfile << "|";
    for(int i = 0; i < captions.size(); ++i) {
        outfile << " " << captions[i] << " |";
    }
    outfile << "\n";

    // Print records
    size_t num_rec = 0;
    // 执行query_plan
    for (executorTreeRoot->beginTuple(); !executorTreeRoot->is_end(); executorTreeRoot->nextTuple()) {
        auto Tuple = executorTreeRoot->Next();
        std::vector<std::string> columns;
        for (auto &col : executorTreeRoot->cols()) {
            std::string col_str;
            char *rec_buf = Tuple->data + col.offset;
            if (col.type == TYPE_INT) {
                int value;
                std::memcpy(&value, rec_buf, sizeof(value));
                col_str = std::to_string(value);
            } else if(col.type==TYPE_BIGINT){
                std::int64_t value;
                std::memcpy(&value,rec_buf,sizeof(value));
                col_str=std::to_string(value);
            } else if (col.type == TYPE_FLOAT) {
                float value;
                std::memcpy(&value, rec_buf, sizeof(value));
                col_str = std::to_string(value);
            } else if (col.type == TYPE_STRING) {
                col_str = std::string((char *)rec_buf, col.len);
                col_str.resize(strlen(col_str.c_str()));
            } else if (col.type == TYPE_DATETIME){
                std::int64_t packed;
                std::memcpy(&packed,rec_buf,sizeof(packed));
                std::string s=std::to_string(packed);
                col_str=s.substr(0, 4) + "-" + s.substr(4, 2) + "-" + s.substr(6, 2)
                                       + " " + s.substr(8, 2) + ":" + s.substr(10, 2) + ":" + s.substr(12, 2);
            }
            columns.push_back(col_str);
        }
        // print record into buffer
        rec_printer.print_record(columns, context);
        // print record into file
        outfile << "|";
        for(int i = 0; i < columns.size(); ++i) {
            outfile << " " << columns[i] << " |";
        }
        outfile << "\n";
        num_rec++;
    }
    outfile.close();
    // Print footer into buffer
    rec_printer.print_separator(context);
    // Print record count into buffer
    RecordPrinter::print_record_count(num_rec, context);
}

static void print_aggregate(const std::string &alias, const std::string &result,
                            Context *context) {
    std::ofstream outfile("output.txt", std::ios::app);
    outfile << "| " << alias << " |\n";
    RecordPrinter printer(1);
    printer.print_record({alias}, context);
    if (context->header_only_) return;

    outfile << "| " << result << " |\n";
    printer.print_record({result}, context);
}

void QlManager::select_count(AbstractExecutor &input, const std::string &alias,
                             Context *context) {
    std::int64_t count = 0;
    for (input.beginTuple(); !input.is_end(); input.nextTuple()) {
        ++count;
    }

    print_aggregate(alias, std::to_string(count), context);
}

void QlManager::select_sum(AbstractExecutor &input, const TabCol &target,
                           const std::string &alias, Context *context) {
    auto col = input.get_col(input.cols(), target);
    if (col->type != TYPE_INT && col->type != TYPE_FLOAT) {
        throw RMDBError("SUM requires an INT or FLOAT column");
    }

    input.beginTuple();
    if (input.is_end()) {
        print_aggregate(alias, "NULL", context);
        return;
    }

    std::int64_t int_sum = 0;
    double float_sum = 0;
    for (; !input.is_end(); input.nextTuple()) {
        auto record = input.Next();
        const char *data = record->data + col->offset;

        if (col->type == TYPE_INT) {
            int value;
            std::memcpy(&value, data, sizeof(value));
            int_sum += value;
        } else {
            float value;
            std::memcpy(&value, data, sizeof(value));
            float_sum += value;
        }
    }

    std::string result = col->type == TYPE_INT
        ? std::to_string(int_sum)
        : std::to_string(float_sum);
    print_aggregate(alias, result, context);
}

static std::string extreme_value(AbstractExecutor &input, const TabCol &target,
                                 bool find_max) {
    auto col = input.get_col(input.cols(), target);
    input.beginTuple();
    if (input.is_end()) return "NULL";

    auto best = input.Next();  // 先用第一行当作当前最优值
    for (input.nextTuple(); !input.is_end(); input.nextTuple()) {
        auto row = input.Next();
        int cmp = ix_compare(row->data + col->offset,
                             best->data + col->offset,
                             col->type, col->len);

        if ((find_max && cmp > 0) || (!find_max && cmp < 0)) {
            best = std::move(row);
        }
    }

    const char *data = best->data + col->offset;
    switch (col->type) {
        case TYPE_INT: {
            int value;
            std::memcpy(&value, data, sizeof(value));
            return std::to_string(value);
        }
        case TYPE_FLOAT: {
            float value;
            std::memcpy(&value, data, sizeof(value));
            return std::to_string(value);
        }
        case TYPE_STRING:
            return std::string(data, strnlen(data, col->len));
        default:
            throw RMDBError("MAX/MIN requires INT, FLOAT or CHAR");
    }
}

void QlManager::select_max(AbstractExecutor &input, const TabCol &target,
                           const std::string &alias, Context *context) {
    print_aggregate(alias, extreme_value(input, target, true), context);
}

void QlManager::select_min(AbstractExecutor &input, const TabCol &target,
                           const std::string &alias, Context *context) {
    print_aggregate(alias, extreme_value(input, target, false), context);
}

// 执行DML语句
void QlManager::run_dml(std::unique_ptr<AbstractExecutor> exec){
    exec->Next();
}
