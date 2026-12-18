#include "stdafx.h"

#include "CtrlProtocol.h"



AppRole g_eAppRole  = ROLE_STANDALONE;

int     g_nCtrlPort = CTRL_DEFAULT_PORT;



CString CCtrlMsg::Get(LPCTSTR key, LPCTSTR def) const

{

    std::map<CString, CString, CStringLess>::const_iterator it = m_kv.find(CString(key));

    return it == m_kv.end() ? CString(def) : it->second;

}



int CCtrlMsg::GetInt(LPCTSTR key, int def) const

{

    CString v = Get(key);

    return v.IsEmpty() ? def : _ttoi(v);

}



__int64 CCtrlMsg::GetInt64(LPCTSTR key, __int64 def) const
{
    CString v = Get(key);
    return v.IsEmpty() ? def : _ttoi64(v);
}

void CCtrlMsg::SetInt64(LPCTSTR key, __int64 val)
{
    CString s;
    s.Format(_T("%I64d"), val);
    m_kv[CString(key)] = s;
}

void CCtrlMsg::Set(LPCTSTR key, LPCTSTR val) { m_kv[CString(key)] = CString(val); }



void CCtrlMsg::SetInt(LPCTSTR key, int val)

{

    CString s;

    s.Format(_T("%d"), val);

    m_kv[CString(key)] = s;

}



namespace

{

    BOOL IsBareValue(const CString& v)

    {

        if (v.IsEmpty()) return FALSE;

        if (v == _T("true") || v == _T("false")) return TRUE;

        for (int i = 0; i < v.GetLength(); ++i)

        {

            TCHAR c = v[i];

            if ((c >= _T('0') && c <= _T('9')) || c == _T('-') || c == _T('+') || c == _T('.')) continue;

            return FALSE;

        }

        return TRUE;

    }



    CString Unescape(const CString& s)

    {

        CString r;

        for (int i = 0; i < s.GetLength(); ++i)

        {

            TCHAR c = s[i];

            if (c == _T('\\') && i + 1 < s.GetLength())

            {

                TCHAR n = s[i + 1];

                if (n == _T('"') || n == _T('\\')) { r += n; ++i; continue; }

            }

            r += c;

        }

        return r;

    }



    CString Escape(const CString& s)

    {

        CString r;

        for (int i = 0; i < s.GetLength(); ++i)

        {

            TCHAR c = s[i];

            if (c == _T('"') || c == _T('\\')) r += _T('\\');

            r += c;

        }

        return r;

    }

}



BOOL CCtrlMsg::Parse(const CString& line, CCtrlMsg& out)

{

    out.m_type.Empty();

    out.m_kv.clear();



    int n = line.GetLength();

    int i = 0;

    while (i < n && _istspace(line[i])) ++i;

    if (i >= n || line[i] != _T('{')) return FALSE;

    ++i;



    while (i < n)

    {

        while (i < n && (_istspace(line[i]) || line[i] == _T(','))) ++i;

        if (i >= n) break;

        if (line[i] == _T('}')) break;

        if (line[i] != _T('"')) return FALSE;

        ++i;



        CString key;

        while (i < n && line[i] != _T('"')) { key += line[i]; ++i; }

        if (i >= n) return FALSE;

        ++i;



        while (i < n && (_istspace(line[i]) || line[i] == _T(':'))) ++i;



        CString val;

        if (i < n && line[i] == _T('"'))

        {

            ++i;

            CString raw;

            while (i < n && line[i] != _T('"')) { raw += line[i]; ++i; }

            if (i >= n) return FALSE;

            ++i;

            val = Unescape(raw);

        }

        else

        {

            while (i < n && line[i] != _T(',') && line[i] != _T('}')) { val += line[i]; ++i; }

            val.Trim();

        }



        if (key == _T("type")) out.m_type = val;

        else out.m_kv[key] = val;



        while (i < n && _istspace(line[i])) ++i;

        if (i < n && line[i] == _T(',')) ++i;

    }

    return !out.m_type.IsEmpty();

}



CString CCtrlMsg::Build() const

{

    CString s;

    s += _T("{\"type\":\"");

    s += Escape(m_type);

    s += _T("\"");



    for (std::map<CString, CString, CStringLess>::const_iterator it = m_kv.begin(); it != m_kv.end(); ++it)

    {

        s += _T(",\"");

        s += Escape(it->first);

        s += _T("\":");

        if (IsBareValue(it->second)) s += it->second;

        else { s += _T("\""); s += Escape(it->second); s += _T("\""); }

    }

    s += _T("}");

    return s;

}



std::string CtrlCodec::ToUtf8(const CString& s)

{

    if (s.IsEmpty()) return std::string();

    int need = WideCharToMultiByte(CP_UTF8, 0, s, s.GetLength(), NULL, 0, NULL, NULL);

    if (need <= 0) return std::string();

    std::string r((size_t)need, '\0');

    WideCharToMultiByte(CP_UTF8, 0, s, s.GetLength(), &r[0], need, NULL, NULL);

    return r;

}



CString CtrlCodec::FromUtf8(const char* p, int n)

{

    if (p == NULL || n <= 0) return CString();

    int need = MultiByteToWideChar(CP_UTF8, 0, p, n, NULL, 0);

    if (need <= 0) return CString();

    CStringW w;

    LPWSTR pBuf = w.GetBuffer(need);

    MultiByteToWideChar(CP_UTF8, 0, p, n, pBuf, need);

    w.ReleaseBuffer(need);

    return CString(w);

}

