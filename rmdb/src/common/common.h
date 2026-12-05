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

#include <cassert>
#include <cstring>
#include <memory>
#include <string>
#include <vector>
#include "defs.h"
#include "record/rm_defs.h"


struct TabCol {
    std::string tab_name;
    std::string col_name;

    friend bool operator<(const TabCol &x, const TabCol &y) {
        return std::make_pair(x.tab_name, x.col_name) < std::make_pair(y.tab_name, y.col_name);
    }
};

struct Value {
    ColType type;  // type of value
    union {
        int int_val;      // int value
        float float_val;  // float value
        std::int64_t bigint_val; //add bigint
    };
    std::string str_val;  // string value

    std::shared_ptr<RmRecord> raw;  // raw record buffer

    void set_int(int int_val_) {
        type = TYPE_INT;
        int_val = int_val_;
    }

    void set_float(float float_val_) {
        type = TYPE_FLOAT;
        float_val = float_val_;
    }

    void set_bigint(std::int64_t value){
        type=TYPE_BIGINT;
        bigint_val=value;
    }

    void set_str(std::string str_val_) {
        type = TYPE_STRING;
        str_val = std::move(str_val_);
    }

    static void check_datetime_format(const std::string &s) {
        const std::string pattern = "####-##-## ##:##:##";
        if (s.size() != pattern.size()) {
            throw RMDBError("Invalid datetime format");
        }

        for (size_t i = 0; i < s.size(); ++i) {
            if (pattern[i] == '#') {
                if (s[i] < '0' || s[i] > '9') {
                    throw RMDBError("Invalid datetime format");
                }
            } else if (s[i] != pattern[i]) {
                throw RMDBError("Invalid datetime format");
            }
        }
    }

    void set_datetime(const std::string &s) {
        check_datetime_format(s);

        int year   = std::stoi(s.substr(0, 4));
        int month  = std::stoi(s.substr(5, 2));
        int day    = std::stoi(s.substr(8, 2));
        int hour   = std::stoi(s.substr(11, 2));
        int minute = std::stoi(s.substr(14, 2));
        int second = std::stoi(s.substr(17, 2));

        if (year < 1000 || month < 1 || month > 12 ||
            hour > 23 || minute > 59 || second > 59) {
            throw RMDBError("Invalid datetime");
        }

        int days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
        bool leap = (year % 400 == 0) || (year % 4 == 0 && year % 100 != 0);
        if (leap) days[1] = 29;

        if (day < 1 || day > days[month - 1]) {
            throw RMDBError("Invalid datetime");
        }

        std::int64_t packed = year;
        for (int part : {month, day, hour, minute, second}) {
            packed = packed * 100 + part;
        }
        bigint_val = packed;
        type = TYPE_DATETIME;
    }
    
    void init_raw(int len) {
        assert(raw == nullptr);
        raw = std::make_shared<RmRecord>(len);
        if (type == TYPE_INT) {
            assert(len == sizeof(int));
            *(int *)(raw->data) = int_val;
        } else if (type == TYPE_FLOAT) {
            assert(len == sizeof(float));
            *(float *)(raw->data) = float_val;
        } else if (type == TYPE_STRING) {
            if (len < (int)str_val.size()) {
                throw StringOverflowError();
            }
            memset(raw->data, 0, len);
            memcpy(raw->data, str_val.c_str(), str_val.size());
        } else if(type==TYPE_BIGINT || type==TYPE_DATETIME){
            assert(len==sizeof(bigint_val));
            memcpy(raw->data,&bigint_val,sizeof(bigint_val));
        }
    }
};

enum CompOp { OP_EQ, OP_NE, OP_LT, OP_GT, OP_LE, OP_GE };

struct Condition {
    TabCol lhs_col;   // left-hand side column
    CompOp op;        // comparison operator
    bool is_rhs_val;  // true if right-hand side is a value (not a column)
    TabCol rhs_col;   // right-hand side column
    Value rhs_val;    // right-hand side value
};

struct SetClause {
    TabCol lhs;
    Value rhs;
};