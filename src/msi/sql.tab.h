/* A Bison parser, made by GNU Bison 3.8.2.  */

/* Bison interface for Yacc-like parsers in C

   Copyright (C) 1984, 1989-1990, 2000-2015, 2018-2021 Free Software Foundation,
   Inc.

   This program is free software: you can redistribute it and/or modify
   it under the terms of the GNU General Public License as published by
   the Free Software Foundation, either version 3 of the License, or
   (at your option) any later version.

   This program is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
   GNU General Public License for more details.

   You should have received a copy of the GNU General Public License
   along with this program.  If not, see <https://www.gnu.org/licenses/>.  */

/* As a special exception, you may create a larger work that contains
   part or all of the Bison parser skeleton and distribute that work
   under terms of your choice, so long as that work isn't itself a
   parser generator using the skeleton or a modified version thereof
   as a parser skeleton.  Alternatively, if you modify or redistribute
   the parser skeleton itself, you may (at your option) remove this
   special exception, which will cause the skeleton and the resulting
   Bison output files to be licensed under the GNU General Public
   License without this special exception.

   This special exception was added by the Free Software Foundation in
   version 2.2 of Bison.  */

/* DO NOT RELY ON FEATURES THAT ARE NOT DOCUMENTED in the manual,
   especially those whose name start with YY_ or yy_.  They are
   private implementation details that can be changed or removed.  */

#ifndef YY_SQL_SQL_TAB_H_INCLUDED
# define YY_SQL_SQL_TAB_H_INCLUDED
/* Debug traces.  */
#ifndef YYDEBUG
# define YYDEBUG 0
#endif
#if YYDEBUG
extern int sql_debug;
#endif

/* Token kinds.  */
#ifndef YYTOKENTYPE
# define YYTOKENTYPE
  enum yytokentype
  {
    YYEMPTY = -2,
    YYEOF = 0,                     /* "end of file"  */
    YYerror = 256,                 /* error  */
    YYUNDEF = 257,                 /* "invalid token"  */
    TK_ALTER = 258,                /* TK_ALTER  */
    TK_AND = 259,                  /* TK_AND  */
    TK_BY = 260,                   /* TK_BY  */
    TK_CHAR = 261,                 /* TK_CHAR  */
    TK_COMMA = 262,                /* TK_COMMA  */
    TK_CREATE = 263,               /* TK_CREATE  */
    TK_DELETE = 264,               /* TK_DELETE  */
    TK_DISTINCT = 265,             /* TK_DISTINCT  */
    TK_DOT = 266,                  /* TK_DOT  */
    TK_EQ = 267,                   /* TK_EQ  */
    TK_FREE = 268,                 /* TK_FREE  */
    TK_FROM = 269,                 /* TK_FROM  */
    TK_GE = 270,                   /* TK_GE  */
    TK_GT = 271,                   /* TK_GT  */
    TK_HOLD = 272,                 /* TK_HOLD  */
    TK_ADD = 273,                  /* TK_ADD  */
    TK_ID = 274,                   /* TK_ID  */
    TK_ILLEGAL = 275,              /* TK_ILLEGAL  */
    TK_INSERT = 276,               /* TK_INSERT  */
    TK_INT = 277,                  /* TK_INT  */
    TK_INTEGER = 278,              /* TK_INTEGER  */
    TK_INTO = 279,                 /* TK_INTO  */
    TK_IS = 280,                   /* TK_IS  */
    TK_KEY = 281,                  /* TK_KEY  */
    TK_LE = 282,                   /* TK_LE  */
    TK_LONG = 283,                 /* TK_LONG  */
    TK_LONGCHAR = 284,             /* TK_LONGCHAR  */
    TK_LP = 285,                   /* TK_LP  */
    TK_LT = 286,                   /* TK_LT  */
    TK_LOCALIZABLE = 287,          /* TK_LOCALIZABLE  */
    TK_MINUS = 288,                /* TK_MINUS  */
    TK_NE = 289,                   /* TK_NE  */
    TK_NOT = 290,                  /* TK_NOT  */
    TK_NULL = 291,                 /* TK_NULL  */
    TK_OBJECT = 292,               /* TK_OBJECT  */
    TK_OR = 293,                   /* TK_OR  */
    TK_ORDER = 294,                /* TK_ORDER  */
    TK_PRIMARY = 295,              /* TK_PRIMARY  */
    TK_RP = 296,                   /* TK_RP  */
    TK_SELECT = 297,               /* TK_SELECT  */
    TK_SET = 298,                  /* TK_SET  */
    TK_SHORT = 299,                /* TK_SHORT  */
    TK_SPACE = 300,                /* TK_SPACE  */
    TK_STAR = 301,                 /* TK_STAR  */
    TK_STRING = 302,               /* TK_STRING  */
    TK_TABLE = 303,                /* TK_TABLE  */
    TK_TEMPORARY = 304,            /* TK_TEMPORARY  */
    TK_UPDATE = 305,               /* TK_UPDATE  */
    TK_VALUES = 306,               /* TK_VALUES  */
    TK_WHERE = 307,                /* TK_WHERE  */
    TK_WILDCARD = 308,             /* TK_WILDCARD  */
    END_OF_FILE = 309,             /* END_OF_FILE  */
    ILLEGAL = 310,                 /* ILLEGAL  */
    SPACE = 311,                   /* SPACE  */
    UNCLOSED_STRING = 312,         /* UNCLOSED_STRING  */
    COMMENT = 313,                 /* COMMENT  */
    FUNCTION = 314,                /* FUNCTION  */
    COLUMN = 315,                  /* COLUMN  */
    TK_LIKE = 317,                 /* TK_LIKE  */
    TK_NEGATION = 318              /* TK_NEGATION  */
  };
  typedef enum yytokentype yytoken_kind_t;
#endif

/* Value type.  */
#if ! defined YYSTYPE && ! defined YYSTYPE_IS_DECLARED
union YYSTYPE
{
#line 77 "sql.y"

    struct sql_str str;
    LPWSTR string;
    column_info *column_list;
    MSIVIEW *query;
    struct expr *expr;
    USHORT column_type;
    int integer;

#line 136 "sql.tab.h"

};
typedef union YYSTYPE YYSTYPE;
# define YYSTYPE_IS_TRIVIAL 1
# define YYSTYPE_IS_DECLARED 1
#endif




int sql_parse (void *info);


#endif /* !YY_SQL_SQL_TAB_H_INCLUDED  */
