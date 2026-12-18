#pragma once

// 控制协议：1 主控 + 5 被控的命令通道（TCP 9900，换行分隔的扁平 JSON）

#include <map>



#define CTRL_DEFAULT_PORT   9900



enum AppRole { ROLE_STANDALONE = 0, ROLE_CTRL = 1, ROLE_AGENT = 2 };



extern AppRole g_eAppRole;      // 由 InitInstance 解析命令行后设置

extern int     g_nCtrlPort;     // /port= 指定，默认 9900



struct CStringLess

{

    bool operator()(const CString& a, const CString& b) const { return a.Compare(b) < 0; }

};



class CCtrlMsg

{

public:

    CString m_type;

    std::map<CString, CString, CStringLess> m_kv;



    CString Get(LPCTSTR key, LPCTSTR def = _T("")) const;

    int     GetInt(LPCTSTR key, int def = 0) const;
    __int64 GetInt64(LPCTSTR key, __int64 def = 0) const;

    void    Set(LPCTSTR key, LPCTSTR val);

    void    SetInt(LPCTSTR key, int val);
    void    SetInt64(LPCTSTR key, __int64 val);



    static BOOL Parse(const CString& line, CCtrlMsg& out);   // 容错解析

    CString Build() const;                                   // 纯数字与 true/false 不加引号

};



namespace CtrlCodec

{

    std::string ToUtf8(const CString& s);

    CString     FromUtf8(const char* p, int n);

}

