// On-screen subtitle reading (ScreenText.h).
// Ported from VI Translator's ocr.rs / main.rs (MIT License, Copyright (c) 2026 Fouad Almalki).
#include "veyra/engine/ScreenText.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <cwctype>
#endif
#include <algorithm>
#include <climits>
#include <cmath>
#include <future>
#include <map>
#include <numeric>
#include <unordered_set>

namespace veyra::engine::screentext {
namespace {
// Character classes (the Windows CT_CTYPE1 bits).
constexpr uint16_t kUpper=0x0001,kLower=0x0002,kSpace=0x0008,kAlpha=0x0100;

uint16_t ctype(wchar_t c){
#ifdef _WIN32
    WORD type=0;
    if(!GetStringTypeW(CT_CTYPE1,&c,1,&type))return 0;
    return uint16_t(type);
#else
    uint16_t type=0;
    if(std::iswalpha(wint_t(c)))type|=kAlpha;
    if(std::iswupper(wint_t(c)))type|=kUpper;
    if(std::iswlower(wint_t(c)))type|=kLower;
    if(std::iswspace(wint_t(c)))type|=kSpace;
    return type;
#endif
}
bool asciiUpper(wchar_t c){return c>=L'A'&&c<=L'Z';}
bool asciiLower(wchar_t c){return c>=L'a'&&c<=L'z';}
bool asciiAlpha(wchar_t c){return asciiUpper(c)||asciiLower(c);}
bool asciiDigit(wchar_t c){return c>=L'0'&&c<=L'9';}
bool asciiAlnum(wchar_t c){return asciiAlpha(c)||asciiDigit(c);}
bool isLetter(wchar_t c){return c<128?asciiAlpha(c):(ctype(c)&kAlpha)!=0;}
bool isAlnum(wchar_t c){return asciiDigit(c)||isLetter(c);}
bool isUpper(wchar_t c){return c<128?asciiUpper(c):(ctype(c)&kUpper)!=0;}
bool isLower(wchar_t c){return c<128?asciiLower(c):(ctype(c)&kLower)!=0;}
bool isSpace(wchar_t c){return c<128?(c==L' '||(c>=9&&c<=13)):(ctype(c)&kSpace)!=0;}
wchar_t toLower(wchar_t c){
    if(c<128)return asciiUpper(c)?wchar_t(c+32):c;
#ifdef _WIN32
    wchar_t out=c;
    if(LCMapStringEx(LOCALE_NAME_INVARIANT,LCMAP_LOWERCASE,&c,1,&out,1,nullptr,nullptr,0)!=1)return c;
    return out;
#else
    return wchar_t(std::towlower(wint_t(c)));
#endif
}
wchar_t toUpper(wchar_t c){
    if(c<128)return asciiLower(c)?wchar_t(c-32):c;
#ifdef _WIN32
    wchar_t out=c;
    if(LCMapStringEx(LOCALE_NAME_INVARIANT,LCMAP_UPPERCASE,&c,1,&out,1,nullptr,nullptr,0)!=1)return c;
    return out;
#else
    return wchar_t(std::towupper(wint_t(c)));
#endif
}
std::wstring lowered(std::wstring s){for(auto& c:s)c=toLower(c);return s;}
bool contains(std::wstring_view set,wchar_t c){return set.find(c)!=std::wstring_view::npos;}

std::vector<std::wstring> splitWhitespace(const std::wstring& s){
    std::vector<std::wstring> out;
    std::wstring cur;
    for(wchar_t c:s){
        if(isSpace(c)){if(!cur.empty())out.push_back(std::move(cur));cur.clear();}
        else cur.push_back(c);
    }
    if(!cur.empty())out.push_back(std::move(cur));
    return out;
}
std::wstring join(const std::vector<std::wstring>& parts,std::wstring_view sep=L" "){
    std::wstring out;
    for(size_t i=0;i<parts.size();++i){if(i)out+=sep;out+=parts[i];}
    return out;
}
// ---- Japanese and Chinese: written without spaces, and the OCR reports nearly every character as a word of its own ----
bool isKatakana(wchar_t c){return (c>=0x30A1&&c<=0x30FA)||(c>=0x30FC&&c<=0x30FE)||(c>=0x31F0&&c<=0x31FF)||(c>=0xFF66&&c<=0xFF9F);}
bool isKana(wchar_t c){return (c>=0x3041&&c<=0x3096)||c==0x309D||c==0x309E||isKatakana(c);}
bool isCjkLetter(wchar_t c){
    return isKana(c)||(c>=0x3400&&c<=0x4DBF)||(c>=0x4E00&&c<=0x9FFF)||(c>=0xF900&&c<=0xFAFF)||(c>=0x3005&&c<=0x3007);
}
// (with the punctuation and the full-width forms)
bool isCjk(wchar_t c){return isCjkLetter(c)||(c>=0x3001&&c<=0x303F)||c==0x30FB||(c>=0xFF01&&c<=0xFF65);}
bool hasCjk(const std::wstring& t){return std::any_of(t.begin(),t.end(),isCjkLetter);}
bool hasCjk(const std::vector<Word>& words){return std::any_of(words.begin(),words.end(),[](const Word& w){return hasCjk(w.text);});}
// What a text is compared by: its words; a character where there are no spaces between words.
std::vector<std::wstring> tokensOf(const std::wstring& s){
    if(std::none_of(s.begin(),s.end(),isCjk))return splitWhitespace(s);
    std::vector<std::wstring> out;
    std::wstring cur;
    auto flush=[&]{if(!cur.empty())out.push_back(std::move(cur));cur.clear();};
    for(wchar_t c:s){
        if(isSpace(c))flush();
        else if(isCjk(c)){flush();out.push_back(std::wstring(1,c));}
        else cur.push_back(c);
    }
    flush();
    return out;
}
std::wstring joinTokens(const std::vector<std::wstring>& parts){
    std::wstring out;
    for(const auto& t:parts){
        if(!out.empty()&&!t.empty()&&!isCjk(out.back())&&!isCjk(t.front()))out+=L' ';
        out+=t;
    }
    return out;
}
// About how many words a text has (two characters of Japanese or Chinese are about one).
size_t wordCount(const std::wstring& s){
    const size_t cjk=size_t(std::count_if(s.begin(),s.end(),isCjkLetter));
    if(!cjk)return splitWhitespace(s).size();
    size_t latin=0;
    for(const auto& t:tokensOf(s))if(!isCjk(t[0])&&std::any_of(t.begin(),t.end(),isAlnum))++latin;
    return latin+(cjk+1)/2;
}
// What a text takes of a translation request: these characters are three bytes each.
size_t requestSize(const std::wstring& s){return s.size()+2*size_t(std::count_if(s.begin(),s.end(),isCjk));}

template<class Pred> std::wstring trimMatches(const std::wstring& s,Pred pred){
    size_t a=0,b=s.size();
    while(a<b&&pred(s[a]))++a;
    while(b>a&&pred(s[b-1]))--b;
    return s.substr(a,b-a);
}
std::wstring trimSpace(const std::wstring& s){return trimMatches(s,isSpace);}
std::wstring textOf(const std::vector<Word>& words){
    std::wstring out;
    for(size_t i=0;i<words.size();++i){if(i)out+=L' ';out+=words[i].text;}
    return out;
}
uint32_t toU32(double v){
    if(!(v>0))return 0;
    if(v>=4294967295.0)return 4294967295u;
    return uint32_t(v);
}
uint32_t median(std::vector<uint32_t> v){
    std::sort(v.begin(),v.end());
    return v[v.size()/2];
}

uint8_t prepValue(Prep mode,int r,int g,int b){
    switch(mode){
    case Prep::WhiteOrColour:{
        const int mx=std::max({r,g,b}),mn=std::min({r,g,b});
        const int v=mx-mn>80?mx:mn; // coloured: its brightness; grey/white: its whiteness
        return uint8_t(std::min(255,(std::max(0,v-150)*255)/105));
    }
    case Prep::White:{
        const int mx=std::max({r,g,b}),mn=std::min({r,g,b});
        return mx-mn>45?uint8_t(0):uint8_t(std::min(255,(std::max(0,mn-130)*255)/90));
    }
    case Prep::Brightest:
    case Prep::Outlined:
    default:
        return uint8_t(std::max({r,g,b}));
    }
}

// Clear the pieces of a mask (8-connected) smaller than minPx pixels or shorter than minH rows.
void dropSpecks(std::vector<bool>& m,size_t w,size_t h,size_t minH,size_t minPx){
    std::vector<bool> seen(w*h,false);
    std::vector<size_t> stack,piece;
    for(size_t start=0;start<w*h;++start){
        if(!m[start]||seen[start])continue;
        seen[start]=true;
        stack.push_back(start);
        piece.clear();
        size_t y0=start/w,y1=start/w;
        while(!stack.empty()){
            const size_t i=stack.back();stack.pop_back();
            piece.push_back(i);
            const size_t x=i%w,y=i/w;
            y0=std::min(y0,y);y1=std::max(y1,y);
            for(int dy=-1;dy<=1;++dy)for(int dx=-1;dx<=1;++dx){
                const long long nx=(long long)x+dx,ny=(long long)y+dy;
                if(nx<0||ny<0||size_t(nx)>=w||size_t(ny)>=h)continue;
                const size_t j=size_t(ny)*w+size_t(nx);
                if(m[j]&&!seen[j]){seen[j]=true;stack.push_back(j);}
            }
        }
        if(piece.size()<minPx||y1-y0+1<minH)for(size_t i:piece)m[i]=false;
    }
}

// Two words OCR glued with a dot it saw in the gap: "my.leg" -> "my leg" (both sides at
// least two lower-case letters, so "e.g." and "U.S." stay).
std::wstring splitGlued(const std::wstring& w){
    const auto dot=w.find(L'.');
    if(dot==std::wstring::npos)return w;
    const std::wstring a=w.substr(0,dot),b=w.substr(dot+1);
    size_t tail=0;
    while(tail<a.size()&&asciiLower(a[a.size()-1-tail]))++tail;
    size_t lead=0;
    while(lead<b.size()&&asciiLower(b[lead]))++lead;
    // the part before the dot is only those letters (after any leading quote or bracket)
    size_t start=0;
    while(start<a.size()&&!isAlnum(a[start]))++start;
    if(tail>=2&&tail==a.size()-start&&lead>=2&&b.find(L'.')==std::wstring::npos)return a+L" "+b;
    return w;
}
} // namespace

Prepared preprocess(const Crop& crop,Prep mode,uint32_t maxDim){
    Prepared out;
    if(crop.w==0||crop.h==0||crop.rgba.size()<size_t(crop.w)*crop.h*4)return out;
    const uint32_t scale=crop.h<60?2:1;
    const uint32_t w=crop.w*scale,h=crop.h*scale;
    std::vector<bool> inside;
    if(mode==Prep::Outlined)inside=outlinedLetters(crop);
    out.bgra.resize(size_t(w)*h*4);
    for(uint32_t y=0;y<h;++y){
        for(uint32_t x=0;x<w;++x){
            const size_t src=size_t(y/scale)*crop.w+x/scale;
            uint8_t v;
            if(!inside.empty())v=inside[src]?0:255;
            else{
                const uint8_t* p=&crop.rgba[src*4];
                v=uint8_t(255-prepValue(mode,p[0],p[1],p[2]));
            }
            uint8_t* d=&out.bgra[(size_t(y)*w+x)*4];
            d[0]=d[1]=d[2]=v;d[3]=255;
        }
    }
    out.w=w;out.h=h;out.back=1.0/double(scale);
    if(maxDim>=16&&(w>maxDim||h>maxDim)){
        // Very large crops: halve until they fit the engine (rare: a whole 4K frame).
        while(out.w>maxDim||out.h>maxDim){
            const uint32_t nw=std::max(1u,out.w/2),nh=std::max(1u,out.h/2);
            std::vector<uint8_t> next(size_t(nw)*nh*4);
            for(uint32_t y=0;y<nh;++y)for(uint32_t x=0;x<nw;++x){
                for(int c=0;c<4;++c){
                    unsigned sum=0;
                    for(uint32_t dy=0;dy<2;++dy)for(uint32_t dx=0;dx<2;++dx){
                        const uint32_t sx=std::min(out.w-1,x*2+dx),sy=std::min(out.h-1,y*2+dy);
                        sum+=out.bgra[(size_t(sy)*out.w+sx)*4+c];
                    }
                    next[(size_t(y)*nw+x)*4+c]=uint8_t((sum+2)/4);
                }
            }
            out.bgra=std::move(next);out.w=nw;out.h=nh;
        }
        out.back=double(crop.w)/double(out.w);
    }
    return out;
}

std::vector<Word> recognizeWith(const Crop& crop,Prep mode,const Engine& engine,uint32_t maxDim,bool zeros){
    std::vector<Word> words;
    const auto prepared=preprocess(crop,mode,maxDim);
    if(prepared.bgra.empty()||!engine)return words;
    const double back=prepared.back;
    for(auto& r:engine(prepared.bgra.data(),prepared.w,prepared.h)){
        Word w;
        w.text=std::move(r.text);
        // a zero with a stroke through it (monospaced game fonts): "A-\u00D8", "A-@"
        if(zeros)for(size_t i=0;i<w.text.size();++i){
            auto& c=w.text[i];
            if(c==L'\u00D8'||c==L'\u00F8'||(c==L'@'&&i>0&&(w.text[i-1]==L'-'||asciiDigit(w.text[i-1]))))c=L'0';
        }
        w.line=r.line;
        w.rect={toU32(r.x*back),toU32(r.y*back),toU32(std::ceil(r.w*back))+1,toU32(std::ceil(r.h*back))+1};
        words.push_back(std::move(w));
    }
    return words;
}

std::pair<int,int> quality(const std::vector<Word>& words,bool english){
    int good=0,bad=0;
    for(const auto& w:words){
        const auto t=trimMatches(w.text,[](wchar_t c){return contains(L".,!?;:\"'()",c);});
        const int n=int(t.size());
        if(n==0)continue;
        if(n==1&&!asciiAlnum(t[0]))continue; // "@", "©": an icon, judged elsewhere
        const bool lettersOk=std::all_of(t.begin(),t.end(),[&](wchar_t c){
            return c==L'\''||(english?asciiAlpha(c)||isCjk(c):isLetter(c)||isCjk(c));
        });
        std::wstring rest;
        for(size_t i=1;i<t.size();++i)if(asciiAlpha(t[i]))rest.push_back(t[i]);
        const bool caseOk=std::all_of(rest.begin(),rest.end(),asciiLower)||std::none_of(t.begin(),t.end(),asciiLower)||hasCjk(t);
        const bool number=std::all_of(t.begin(),t.end(),[](wchar_t c){return asciiDigit(c)||c==L','||c==L'$';});
        if((lettersOk&&caseOk)||number)good+=n;else bad+=n;
    }
    return {good,bad};
}

std::vector<Word> dropJunk(std::vector<Word> words){
    std::vector<Word> out;
    out.reserve(words.size());
    for(auto& w:words){
        const auto t=trimSpace(w.text);
        const size_t letters=size_t(std::count_if(t.begin(),t.end(),isLetter));
        const bool junky=std::any_of(t.begin(),t.end(),[](wchar_t c){return contains(L"\"“”•|=~_^`",c);})
            ||((!t.empty()&&(t.front()==L'\''||t.back()==L'\''))&&letters<=2);
        if(!(junky&&letters<=2))out.push_back(std::move(w));
    }
    return out;
}

std::vector<Word> dropTallWords(std::vector<Word> words){
    if(words.size()<3)return words;
    std::vector<uint32_t> hs;
    for(const auto& w:words)hs.push_back(w.rect.h);
    const uint32_t limit=median(hs)*2;
    std::erase_if(words,[&](const Word& w){return w.rect.h>limit;});
    return words;
}

bool similarAtLeast(const std::wstring& a0,const std::wstring& b0,double threshold){
    if(a0.empty()||b0.empty())return false;
    const auto a=lowered(a0),b=lowered(b0);
    const size_t la=a.size(),lb=b.size(),longest=std::max(la,lb);
    // the edit distance is at least the difference in length: too different without working it out
    if(double(la>lb?la-lb:lb-la)>=double(longest)*(1.0-threshold))return false;
    std::vector<size_t> prev(lb+1),cur(lb+1);
    std::iota(prev.begin(),prev.end(),size_t(0));
    for(size_t i=1;i<=la;++i){
        cur[0]=i;
        for(size_t j=1;j<=lb;++j){
            const size_t cost=a[i-1]!=b[j-1]?1:0;
            cur[j]=std::min({prev[j]+1,cur[j-1]+1,prev[j-1]+cost});
        }
        std::swap(prev,cur);
    }
    return 1.0-double(prev[lb])/double(longest)>threshold;
}

bool similar(const std::wstring& a0,const std::wstring& b0){return similarAtLeast(a0,b0,0.85);}

// How clean a reading of English text looks: ordinary words score, odd letters and punctuation inside words cost.
int textScore(const std::wstring& text){
    int score=0;
    for(size_t i=0;i<text.size();++i){
        const wchar_t c=text[i];
        if(asciiAlpha(c)||isCjk(c))++score;
        else if(c>=128&&isLetter(c))score-=4;
        else if(contains(L".,;:'",c)&&i>0&&i+1<text.size()&&asciiAlnum(text[i-1])&&asciiAlnum(text[i+1]))score-=3;
    }
    return score;
}

bool agree(const std::wstring& a,const std::wstring& b){
    const bool ea=trimSpace(a).empty(),eb=trimSpace(b).empty();
    if(ea&&eb)return true;
    if(ea||eb)return false;
    if(similar(a,b))return true;
    const auto& shorter=a.size()<=b.size()?a:b;
    const auto& longer=a.size()<=b.size()?b:a;
    return longer.find(shorter)!=std::wstring::npos;
}

bool wordsOutOfOrder(const std::vector<Word>& words){
    for(size_t i=1;i<words.size();++i){
        const auto& p=words[i-1];const auto& q=words[i];
        const long long dy=(long long)p.rect.y-(long long)q.rect.y;
        const bool sameRow=(dy<0?-dy:dy)<(long long)std::max(p.rect.h,q.rect.h)/2;
        if((p.line==q.line||sameRow)&&q.rect.x+q.rect.w<p.rect.x)return true;
    }
    return false;
}

std::vector<bool> outlinedLetters(const Crop& c){
    const size_t w=c.w,h=c.h;
    std::vector<int> lum(w*h);
    for(size_t i=0;i<w*h;++i){const uint8_t* p=&c.rgba[i*4];lum[i]=std::max({p[0],p[1],p[2]});}
    // the outline is dark grey, lighter where video compression smeared it
    auto dark=[&](size_t i){return lum[i]<130;};
    // a stroke is a small part of the text's height; the area holds about one line
    const size_t reach=std::clamp<size_t>(h/9,3,12);
    std::vector<bool> m(w*h,false);
    for(size_t y=0;y<h;++y){
        for(size_t x=0;x<w;++x){
            const size_t i=y*w+x;
            if(lum[i]<170)continue;
            auto side=[&](int dx,int dy){
                for(size_t k=1;k<=reach;++k){
                    const long long nx=(long long)x+dx*(long long)k,ny=(long long)y+dy*(long long)k;
                    if(nx>=0&&ny>=0&&size_t(nx)<w&&size_t(ny)<h&&dark(size_t(ny)*w+size_t(nx)))return true;
                }
                return false;
            };
            m[i]=(side(-1,0)&&side(1,0))||(side(0,-1)&&side(0,1));
        }
    }
    // specks that pass too (gravel, glints) make the OCR lose whole words: only letter-sized pieces stay
    dropSpecks(m,w,h,std::max<size_t>(h/16,5),12);
    // one pixel thicker: the strokes come out thin, and the OCR reads solid letters best
    auto thick=m;
    for(size_t y=1;y+1<h;++y){
        for(size_t x=1;x+1<w;++x){
            const size_t i=y*w+x;
            if(!m[i]&&(m[i-1]||m[i+1]||m[i-w]||m[i+w])&&lum[i]>=150)thick[i]=true;
        }
    }
    return thick;
}

namespace {
// The crop made smaller (area average): the OCR misreads other letters at another size, which makes it an independent second look.
Crop shrunk(const Crop& c,double k){
    Crop out;
    out.w=std::max(1u,uint32_t(c.w*k));out.h=std::max(1u,uint32_t(c.h*k));
    out.rgba.resize(size_t(out.w)*out.h*4);
    struct Span{uint32_t first=0,count=0;uint32_t weight[4]={};};
    auto spans=[](uint32_t from,uint32_t to){
        std::vector<Span> v(to);
        const double step=double(from)/double(to);
        for(uint32_t i=0;i<to;++i){
            const double a=i*step,b=std::min(double(from),a+step);
            auto& q=v[i];
            q.first=std::min(from-1,uint32_t(a));
            for(uint32_t p=q.first;p<from&&double(p)<b&&q.count<4;++p)
                q.weight[q.count++]=uint32_t(std::lround((std::min(b,p+1.0)-std::max(a,double(p)))*256.0));
        }
        return v;
    };
    const auto xs=spans(c.w,out.w),ys=spans(c.h,out.h);
    for(uint32_t y=0;y<out.h;++y)for(uint32_t x=0;x<out.w;++x){
        uint32_t sum[3]={},total=0;
        for(uint32_t j=0;j<ys[y].count;++j)for(uint32_t i=0;i<xs[x].count;++i){
            const uint32_t weight=ys[y].weight[j]*xs[x].weight[i];
            const uint8_t* p=&c.rgba[(size_t(ys[y].first+j)*c.w+xs[x].first+i)*4];
            for(int n=0;n<3;++n)sum[n]+=weight*p[n];
            total+=weight;
        }
        uint8_t* d=&out.rgba[(size_t(y)*out.w+x)*4];
        for(int n=0;n<3;++n)d[n]=uint8_t(total?(sum[n]+total/2)/total:0);
        d[3]=255;
    }
    return out;
}

// Letters and digits only: how two readings of one word are compared (punctuation comes and goes, capitals count).
std::wstring core(const std::wstring& t){
    std::wstring out;
    for(wchar_t c:t)if(isAlnum(c))out.push_back(c);
    return out;
}
double shared(uint32_t a0,uint32_t an,uint32_t b0,uint32_t bn){
    return std::max(0.0,std::min(double(a0)+an,double(b0)+bn)-std::max(double(a0),double(b0)));
}
// `b` is where `a` is: most of it lies inside a's box.
bool samePlace(const Word& a,const Word& b){
    return shared(a.rect.x,a.rect.w,b.rect.x,b.rect.w)>0.5*b.rect.w&&shared(a.rect.y,a.rect.h,b.rect.y,b.rect.h)>0.4*std::min(a.rect.h,b.rect.h);
}
bool touches(const Word& a,const Word& b){
    return shared(a.rect.x,a.rect.w,b.rect.x,b.rect.w)>0.2*std::min(a.rect.w,b.rect.w)&&shared(a.rect.y,a.rect.h,b.rect.y,b.rect.h)>0.3*std::min(a.rect.h,b.rect.h);
}
} // namespace

// ---- Readings of Japanese and Chinese, character by character ----
namespace {
// The size of a character's box: the long side (a long vowel mark is a flat line, a comma a dot).
double sizeOf(const Rect& r){return double(std::max(r.w,r.h));}
// Two boxes at one place of the line, whatever their heights are ("\u30FC" and "-" are both flat).
double overlapX(const Rect& a,const Rect& b){return shared(a.x,a.w,b.x,b.w);}
bool sameRow(const Rect& a,const Rect& b){
    return std::abs((a.y+a.h/2.0)-(b.y+b.h/2.0))<0.5*std::max(sizeOf(a),sizeOf(b));
}
bool sameSpot(const Word& a,const Word& b){return sameRow(a.rect,b.rect)&&overlapX(a.rect,b.rect)>0.5*std::max(a.rect.w,b.rect.w);}
bool meets(const Word& a,const Word& b){return sameRow(a.rect,b.rect)&&overlapX(a.rect,b.rect)>0.25*std::min(a.rect.w,b.rect.w);}
// The kana without its voicing marks (the small strokes the OCR loses most: "\u3060" read as "\u305F"); 0 when it is not one that can have them.
wchar_t unvoiced(wchar_t c){
    static constexpr std::wstring_view plain=L"かきくけこさしすせそたちつてとはひふへほうカキクケコサシスセソタチツテトハヒフヘホウ";
    static constexpr std::wstring_view voiced=L"がぎぐげござじずぜぞだぢづでどばびぶべぼゔガギグゲゴザジズゼゾダヂヅデドバビブベボヴ";
    const auto at=voiced.find(c);
    return at==std::wstring_view::npos?wchar_t(0):plain[at];
}
bool voicedOf(const std::wstring& a,const std::wstring& b){return a.size()==1&&b.size()==1&&unvoiced(a[0])==b[0]&&b[0]!=0;}
bool flat(wchar_t c){return contains(/* i18n: bilingual */ L"-\u2010\u2013\u2014\u2015\u2212\u4E00\u30FC\uFF0D\uFF70",c);}
// Characters of one shape that only their neighbours tell apart: between katakana they are katakana.
wchar_t asKatakana(wchar_t c){
    if(flat(c))return L'\u30FC';
    static constexpr std::wstring_view from=/* i18n: bilingual */ L"口力夕工二八卜へ",to=/* i18n: bilingual */ L"ロカタエニハトヘ";
    const auto at=from.find(c);
    return at==std::wstring_view::npos?c:to[at];
}
Merged mergeCharacters(const std::vector<std::vector<Word>>& all,size_t lead){
    Merged out;
    auto readings=all;
    auto letters=[](const std::vector<Word>& v){size_t n=0;for(const auto& w:v)n+=size_t(std::count_if(w.text.begin(),w.text.end(),isCjkLetter));return n;};
    // an upright stroke is no "one" and no long vowel (the edge of a box, a cursor)
    for(auto& reading:readings)std::erase_if(reading,[](const Word& w){return w.text.empty()||(w.text.size()==1&&flat(w.text[0])&&w.rect.w<=w.rect.h);});
    size_t baseAt=0;
    for(size_t r=1;r<readings.size();++r)if(letters(readings[r])*10>letters(readings[baseAt])*12)baseAt=r;
    if(lead<readings.size()&&letters(readings[lead]))baseAt=lead;
    auto base=readings[baseAt];
    // One character read as a mark and the rest of it ("!\u3053" for "\u306B"): another reading has it in one piece.
    for(size_t r=0;r<readings.size();++r){
        if(r==baseAt)continue;
        for(const auto& o:readings[r]){
            if(o.text.size()!=1||!isCjkLetter(o.text[0]))continue;
            std::vector<size_t> parts;bool scrap=false;
            for(size_t i=0;i<base.size();++i)if(sameRow(o.rect,base[i].rect)&&overlapX(o.rect,base[i].rect)>0.7*base[i].rect.w){
                parts.push_back(i);
                scrap=scrap||(base[i].text.size()==1&&!isCjkLetter(base[i].text[0]));
            }
            if(parts.size()!=2||!scrap)continue;
            base[parts[0]]={o.text,o.rect,base[parts[0]].line};
            base.erase(base.begin()+std::ptrdiff_t(parts[1]));
        }
    }
    size_t total=0,agreedLetters=0;
    auto count=[&](const Word& w,bool agreed){const size_t n=core(w.text).size();total+=n;if(agreed)agreedLetters+=n;else if(n)out.unsupported=true;};
    for(auto w:base){
        std::vector<std::wstring> said;
        for(size_t r=0;r<readings.size();++r){
            if(r==baseAt)continue;
            const auto at=std::find_if(readings[r].begin(),readings[r].end(),[&](const Word& o){return sameSpot(w,o);});
            if(at!=readings[r].end())said.push_back(at->text);
        }
        bool agreed=std::find(said.begin(),said.end(),w.text)!=said.end();
        // the voicing marks are lost, hardly ever made up: one reading that has them is right
        for(const auto& t:said){
            if(voicedOf(t,w.text)){w.text=t;agreed=true;break;}
            if(voicedOf(w.text,t))agreed=true;
        }
        if(!agreed&&said.size()>=2&&said[0]==said[1]&&hasCjk(said[0])){w.text=said[0];agreed=true;}
        // a Latin word that lost a letter at an end ("eo" for "Leo")
        if(!agreed&&w.text.size()>=2&&std::all_of(w.text.begin(),w.text.end(),asciiAlpha))for(size_t r=0;r<readings.size()&&!agreed;++r)for(const auto& o:readings[r]){
            if(r==baseAt||o.text.size()!=w.text.size()+1||o.text.find(w.text)==std::wstring::npos||!std::all_of(o.text.begin(),o.text.end(),asciiAlpha)||
               !meets(o,w)||std::any_of(base.begin(),base.end(),[&](const Word& x){return !(core(x.text).empty()&&!isCjk(x.text[0]))&&sameRow(o.rect,x.rect)&&overlapX(o.rect,x.rect)>0.25*std::min(o.rect.w,x.rect.w)&&x.rect.x!=w.rect.x;}))continue;
            w.text=o.text;w.rect=o.rect;agreed=true;break;
        }
        count(w,agreed);
        out.words.push_back(std::move(w));
    }
    // Characters and lines only another reading has.
    uint32_t nextLine=0;
    for(const auto& w:out.words)nextLine=std::max(nextLine,w.line+1);
    for(size_t r=0;r<readings.size();++r){
        if(r==baseAt)continue;
        std::map<uint32_t,std::vector<const Word*>> lines;
        for(const auto& w:readings[r])if(std::none_of(out.words.begin(),out.words.end(),[&](const Word& o){return meets(o,w);}))lines[w.line].push_back(&w);
        for(auto& [line,members]:lines){
            (void)line;
            std::sort(members.begin(),members.end(),[](const Word* a,const Word* b){return a->rect.x<b->rect.x;});
            std::vector<const Word*> loose;
            for(const auto* w:members){
                if(!hasCjk(w->text)&&!(w->text.size()==1&&(flat(w->text[0])||contains(L"\u3001\u3002",w->text[0]))))continue;
                // beside a character of the result: a gap in its line, or the end of it
                const Word* host=nullptr;double size=0;
                for(const auto& o:out.words){
                    if(!sameRow(o.rect,w->rect)||!hasCjk(o.text))continue;
                    const double gap=std::max(double(w->rect.x)-(double(o.rect.x)+o.rect.w),double(o.rect.x)-(double(w->rect.x)+w->rect.w));
                    if(flat(w->text[0])&&!(isKatakana(o.text.back())&&o.rect.x<w->rect.x))continue; // (a long vowel follows a katakana; any other dash is scenery)
                    if(gap<0.8*sizeOf(o.rect)&&sizeOf(w->rect)<1.5*sizeOf(o.rect)&&(!host||sizeOf(o.rect)>size)){host=&o;size=sizeOf(o.rect);}
                }
                if(!host){loose.push_back(w);continue;}
                Word add=*w;add.line=host->line;
                count(add,false);
                out.words.push_back(std::move(add));
            }
            size_t n=0;bool agreed=false;
            for(const auto* w:loose){
                n+=size_t(std::count_if(w->text.begin(),w->text.end(),isCjkLetter));
                for(size_t q=0;q<readings.size();++q)if(q!=r)agreed=agreed||std::any_of(readings[q].begin(),readings[q].end(),[&](const Word& o){return hasCjk(o.text)&&o.text==w->text&&sameSpot(o,*w);});
            }
            if(n<2||(!agreed&&n<3&&loose.size()!=n))continue;
            for(const auto* w:loose){Word add=*w;add.line=nextLine;count(add,agreed);out.words.push_back(std::move(add));}
            ++nextLine;
        }
    }
    std::stable_sort(out.words.begin(),out.words.end(),[](const Word& a,const Word& b){return a.line!=b.line?a.line<b.line:a.rect.x<b.rect.x;});
    out.agreement=total?double(agreedLetters)/double(total):1.0;
    return out;
}
} // namespace

// Word by word instead of one reading for the whole picture: a pass that reads one paragraph best may lose letters of the next one.
Merged mergeReadings(const std::vector<std::vector<Word>>& readings,bool english,size_t lead){
    Merged out;
    if(readings.empty())return out;
    if(!english&&std::any_of(readings.begin(),readings.end(),[](const auto& reading){return hasCjk(reading);}))return mergeCharacters(readings,lead);
    size_t baseAt=0;
    while(baseAt+1<readings.size()&&readings[baseAt].empty())++baseAt;
    {
        // The first reading leads, unless another one has all of its text and not one odd word (white letters over a colourful picture).
        const auto [firstGood,firstBad]=quality(readings[baseAt],english);
        int most=firstGood;
        if(lead<readings.size()&&!readings[lead].empty())baseAt=lead;
        else if(firstBad>0)for(size_t r=baseAt+1;r<readings.size();++r){
            const auto [g,b]=quality(readings[r],english);
            if(b==0&&g>=8&&g>most){most=g;baseAt=r;}
        }
    }
    auto base=readings[baseAt];
    auto good=[&](const Word& w){const auto [g,b]=quality({w},english);return g>=2&&b==0;};
    // A word the first reading has only a scrap of, a bracket or one letter ("(" for "(uses", whose letters are green in a white sentence).
    for(auto& w:base){
        const auto own=core(w.text);
        if(own.size()>1||own==L"I"||own==L"a"||own==L"A"||(own.size()==1&&asciiDigit(own[0])))continue;
        for(size_t r=0;r<readings.size();++r){
            if(r==baseAt)continue;
            const auto whole=std::find_if(readings[r].begin(),readings[r].end(),[&](const Word& o){
                return good(o)&&samePlace(o,w)&&o.rect.w>w.rect.w&&o.rect.h<2*w.rect.h&&o.text.find(w.text)!=std::wstring::npos&&
                    std::none_of(base.begin(),base.end(),[&](const Word& x){return &x!=&w&&touches(o,x);});});
            if(whole==readings[r].end())continue;
            w.text=whole->text;w.rect=whole->rect;
            break;
        }
    }
    // a word the first reading tore apart ("T Urn") that another has whole
    for(size_t r=0;r<readings.size();++r){
        if(r==baseAt)continue;
        for(const auto& o:readings[r]){
            if(core(o.text).size()<3||!good(o))continue;
            std::vector<size_t> parts;
            for(size_t i=0;i<base.size();++i)if(samePlace(o,base[i]))parts.push_back(i);
            if(parts.size()<2)continue;
            std::sort(parts.begin(),parts.end(),[&](size_t a,size_t b){return base[a].rect.x<base[b].rect.x;});
            std::wstring joinedParts;bool scrap=false,broken=false;
            for(size_t i:parts){
                const auto c=core(base[i].text);
                joinedParts+=c;
                if(quality({base[i]},english).second>0)broken=true; // ("recon) n) ended")
                if(c.size()==1&&c!=L"I"&&c!=L"a"&&c!=L"A")scrap=true; // (two real words another reading glued stay two)
            }
            const auto whole=core(o.text);
            if(!(scrap&&lowered(joinedParts)==lowered(whole))&&!(broken&&similarAtLeast(joinedParts,whole,0.6)))continue;
            base[parts[0]]={o.text,o.rect,base[parts[0]].line};
            std::sort(parts.begin()+1,parts.end());
            for(size_t k=parts.size();k-->1;)base.erase(base.begin()+std::ptrdiff_t(parts[k]));
        }
    }
    // capitals in a line of small letters ("YOU will fall"): letters of one shape in both cases (o, u, w, s) are read as either
    auto allCaps=[&](const std::wstring& t){const auto c=core(t);return c.size()>=2&&std::all_of(c.begin(),c.end(),isUpper);};
    std::map<uint32_t,int> smallLetters; // per line: words with small letters less words in capitals
    for(const auto& w:base)if(core(w.text).size()>=2)smallLetters[w.line]+=allCaps(w.text)?-1:1;
    size_t letters=0,agreedLetters=0;
    auto count=[&](const Word& w,bool agreed){const auto n=core(w.text).size();letters+=n;if(agreed)agreedLetters+=n;else if(n)out.unsupported=true;};
    for(const auto& w:base){
        const auto own=core(w.text);
        std::vector<Word> said; // what each other reading has at this place, as one word
        bool agreed=false;
        for(size_t r=0;r<readings.size();++r){
            if(r==baseAt)continue;
            Word at;
            std::vector<const Word*> parts;
            for(const auto& o:readings[r])if(samePlace(w,o))parts.push_back(&o);
            std::stable_sort(parts.begin(),parts.end(),[](const Word* a,const Word* b){return a->rect.x<b->rect.x;});
            for(const auto* o:parts){
                if(at.text.empty())at.rect=o->rect;
                else{
                    const uint32_t x1=std::max(at.rect.x+at.rect.w,o->rect.x+o->rect.w),y1=std::max(at.rect.y+at.rect.h,o->rect.y+o->rect.h);
                    at.rect.x=std::min(at.rect.x,o->rect.x);at.rect.y=std::min(at.rect.y,o->rect.y);at.rect.w=x1-at.rect.x;at.rect.h=y1-at.rect.y;
                    at.text+=L' ';
                }
                at.text+=o->text;
            }
            if(at.text.empty())continue;
            if(core(at.text)==own)agreed=true;
            said.push_back(std::move(at));
        }
        Word pick=w;
        // The word as another reading has it, with that reading's box when this one's is a good deal wider: the letters this one had too many
        // were something beside the word (a button's icon), and the box would go on covering it.
        auto takeWord=[&](const Word& o){pick.text=o.text;if(o.rect.w>0&&w.rect.w>o.rect.w+o.rect.h/2)pick.rect=o.rect;};
        // (a reading known to be the clear one: the others lose the same letters where the picture shows through)
        if(!agreed&&!(baseAt==lead&&good(w))){
            for(size_t a=0;a<said.size()&&!agreed;++a)for(size_t b=a+1;b<said.size();++b){
                const auto ca=core(said[a].text);
                if(ca.empty()||ca!=core(said[b].text))continue;
                // the two others say the same: taken, unless it is no word and this one is, or only its capitals differ in a line of small letters
                if((good(w)&&!good(said[a]))||(allCaps(ca)&&lowered(ca)==lowered(own)&&smallLetters[w.line]>0))continue;
                takeWord(said[a]);agreed=true;break;
            }
            // nobody agrees: a word that looks like one is better than one that does not
            if(!agreed&&!good(w))for(const auto& o:said)if(good(o)&&core(o.text).size()+1>=own.size()){takeWord(o);break;}
        }
        if(allCaps(pick.text)&&smallLetters[w.line]>0){
            const auto same=lowered(core(pick.text));
            if(!allCaps(w.text)&&lowered(own)==same)pick.text=w.text;
            else for(const auto& o:said)if(!allCaps(o.text)&&lowered(core(o.text))==same){pick.text=o.text;break;}
        }
        count(pick,agreed);
        out.words.push_back(std::move(pick));
    }
    // words only another reading has
    uint32_t nextLine=0;
    for(const auto& w:out.words)nextLine=std::max(nextLine,w.line+1);
    for(size_t r=0;r<readings.size();++r){
        if(r==baseAt)continue;
        std::map<uint32_t,uint32_t> lineOf; // this reading's lines that are not in the result yet
        for(const auto& w:readings[r]){
            // (one digit is a word when it stands between the words of a sentence: "uses 2 magic power")
            const bool digit=w.text.size()==1&&asciiDigit(w.text[0])&&[&]{
                bool before=false,after=false;
                for(const auto& o:readings[r]){
                    if(o.line!=w.line||!good(o))continue;
                    const double left=double(w.rect.x)-(double(o.rect.x)+o.rect.w),right=double(o.rect.x)-(double(w.rect.x)+w.rect.w);
                    before=before||(left>=0&&left<0.8*w.rect.h);after=after||(right>=0&&right<0.8*w.rect.h);
                }
                return before&&after;
            }();
            if(!good(w)&&!digit)continue;
            if(std::any_of(out.words.begin(),out.words.end(),[&](const Word& o){return touches(o,w);}))continue;
            bool agreed=false;
            for(size_t q=0;q<readings.size()&&!agreed;++q)if(q!=r)
                agreed=std::any_of(readings[q].begin(),readings[q].end(),[&](const Word& o){return samePlace(w,o)&&core(o.text)==core(w.text);});
            // the line it belongs to: the nearest word at its height, no further than a wide space
            const Word* host=nullptr;double nearest=2.5*w.rect.h;
            for(const auto& o:out.words){
                if(shared(o.rect.y,o.rect.h,w.rect.y,w.rect.h)<0.5*std::min(o.rect.h,w.rect.h)||std::max(o.rect.h,w.rect.h)>2*std::min(o.rect.h,w.rect.h))continue;
                const double gap=std::max(double(w.rect.x)-(double(o.rect.x)+o.rect.w),double(o.rect.x)-(double(w.rect.x)+w.rect.w));
                if(gap<nearest){nearest=gap;host=&o;}
            }
            Word add=w;
            if(host)add.line=host->line;
            else{
                if(!agreed){
                    // a line only this reading saw: taken when it is a line of words, not scenery read as one
                    size_t fine=0,all=0;
                    std::wstring line;
                    for(const auto& o:readings[r])if(o.line==w.line){++all;if(good(o))++fine;line+=o.text+L' ';}
                    if(fine<3||fine*4<all*3||(english&&!looksLikeWords(line)))continue;
                }
                auto [at,fresh]=lineOf.try_emplace(w.line,nextLine);
                if(fresh)++nextLine;
                add.line=at->second;
            }
            count(add,agreed);
            out.words.push_back(std::move(add));
        }
    }
    if(nextLine&&readings.size()>1){
        // lines that were added take their place from the top down (a subtitle's text is its lines in this order)
        std::map<uint32_t,uint32_t> top;
        for(const auto& w:out.words){auto [at,fresh]=top.try_emplace(w.line,w.rect.y);if(!fresh)at->second=std::min(at->second,w.rect.y);}
        uint32_t known=0;
        for(const auto& w:base)known=std::max(known,w.line+1);
        if(!top.empty()&&top.rbegin()->first>=known){
            std::vector<std::pair<uint32_t,uint32_t>> order;
            for(const auto& [line,y]:top)order.push_back({y,line});
            std::stable_sort(order.begin(),order.end());
            std::map<uint32_t,uint32_t> number;
            for(size_t i=0;i<order.size();++i)number[order[i].second]=uint32_t(i);
            for(auto& w:out.words)w.line=number[w.line];
        }
    }
    std::stable_sort(out.words.begin(),out.words.end(),[](const Word& a,const Word& b){
        return a.line!=b.line?a.line<b.line:a.rect.x<b.rect.x;
    });
    out.agreement=letters?double(agreedLetters)/double(letters):1.0;
    return out;
}

// In some game fonts the l ends in a curl and the OCR reads it as t at random ("calling" / "catting", "will" / "wilt"), at any size. The
// picture tells them apart: a t has a bar across it at the height of the small letters, an l is only its stem there.
void fixBarlessT(const Crop& crop,std::vector<Word>& words){
    if(crop.rgba.size()<size_t(crop.w)*crop.h*4)return;
    for(auto& w:words){
        if(w.rect.h<14||w.text.find(L't')==std::wstring::npos||w.text.find(L' ')!=std::wstring::npos)continue;
        const uint32_t margin=std::max(2u,w.rect.h/8);
        const uint32_t x0=w.rect.x>2?w.rect.x-2:0,x1=std::min(crop.w,w.rect.x+w.rect.w+2);
        const uint32_t y0=w.rect.y>margin?w.rect.y-margin:0,y1=std::min(crop.h,w.rect.y+w.rect.h+margin);
        uint32_t rgb=0;
        if(x1<=x0||y1<=y0||!estimateTextColor(crop,int(x0),int(y0),int(x1),int(y1),rgb))continue;
        auto light=[&](uint32_t x,uint32_t y){const uint8_t* p=&crop.rgba[(size_t(y)*crop.w+x)*4];return int((p[0]*2126u+p[1]*7152u+p[2]*722u)/10000u);};
        const int ink=colorBrightness(rgb);
        std::vector<int> all;
        for(uint32_t y=y0;y<y1;y+=2)for(uint32_t x=x0;x<x1;x+=2)all.push_back(light(x,y));
        std::nth_element(all.begin(),all.begin()+std::ptrdiff_t(all.size()/2),all.end());
        const int back=all[all.size()/2]; // most of a word's box is background
        if(std::abs(ink-back)<60)continue;
        auto inked=[&](uint32_t x,uint32_t y){return std::abs(light(x,y)-back)*2>std::abs(ink-back);};
        // the letters: runs of columns with ink in them; only when there are as many as characters is it known which is which
        struct Run{uint32_t x0,x1,top,bottom;};
        std::vector<Run> runs;
        bool inside=false;
        for(uint32_t x=x0;x<x1;++x){
            uint32_t top=y1,bottom=0;
            for(uint32_t y=y0;y<y1;++y)if(inked(x,y)){top=std::min(top,y);bottom=y;}
            if(top==y1){inside=false;continue;}
            if(!inside)runs.push_back({x,x+1,top,bottom});
            else{auto& r=runs.back();r.x1=x+1;r.top=std::min(r.top,top);r.bottom=std::max(r.bottom,bottom);}
            inside=true;
        }
        if(runs.size()!=w.text.size())continue;
        std::vector<uint32_t> tops,bottoms; // of the small letters: where the bar of a t is, and the line they stand on
        for(size_t c=0;c<runs.size();++c)if(contains(L"aceimnorsuvwxz",w.text[c])&&w.text[c]!=L'i'){tops.push_back(runs[c].top);bottoms.push_back(runs[c].bottom);}
        if(tops.empty())continue;
        const uint32_t top=median(tops),bottom=median(bottoms);
        if(bottom<top+8)continue;
        const uint32_t size=bottom-top;
        for(size_t c=0;c<runs.size();++c){
            if(w.text[c]!=L't')continue;
            const auto& r=runs[c];
            if(r.top+size/8>=top||r.bottom+size/4<bottom)continue; // not a letter that rises over the small ones and stands on their line
            auto width=[&](uint32_t y){uint32_t n=0;for(uint32_t x=r.x0;x<r.x1;++x)n+=inked(x,y);return n;};
            uint32_t bar=0,stem=UINT32_MAX;
            for(uint32_t y=top-std::min(top,size/8);y<=top+size/4;++y)bar=std::max(bar,width(y));
            for(uint32_t y=top+size*2/5;y<=top+size*3/5;++y)stem=std::min(stem,width(y));
            if(stem>=2&&stem!=UINT32_MAX&&bar*10<stem*14)w.text[c]=L'l';
        }
    }
}

namespace {
bool listMark(const std::wstring& t);
// The background and the ink of the text in a box; false when they are not clearly apart.
struct Ink {
    const Crop& crop;
    int back=0,ink=0;
    int light(uint32_t x,uint32_t y)const{const uint8_t* p=&crop.rgba[(size_t(y)*crop.w+x)*4];return int((p[0]*2126u+p[1]*7152u+p[2]*722u)/10000u);}
    bool at(uint32_t x,uint32_t y)const{return std::abs(light(x,y)-back)*2>std::abs(ink-back);}
    bool measure(const Rect& r){
        const uint32_t x1=std::min(crop.w,r.x+r.w),y1=std::min(crop.h,r.y+r.h);
        uint32_t rgb=0;
        if(r.x>=x1||r.y>=y1||!estimateTextColor(crop,int(r.x),int(r.y),int(x1),int(y1),rgb))return false;
        ink=colorBrightness(rgb);
        std::vector<int> all;
        for(uint32_t y=r.y;y<y1;y+=2)for(uint32_t x=r.x;x<x1;x+=2)all.push_back(light(x,y));
        std::nth_element(all.begin(),all.begin()+std::ptrdiff_t(all.size()/2),all.end());
        back=all[all.size()/2]; // most of a word's box is background
        return std::abs(ink-back)>=40;
    }
    // The box around the ink in an area (x1,y1 exclusive); false when there is none.
    bool box(uint32_t x0,uint32_t y0,uint32_t x1,uint32_t y1,Rect& out)const{
        uint32_t l=x1,t=y1,r=x0,b=y0;
        for(uint32_t y=y0;y<y1;++y)for(uint32_t x=x0;x<x1;++x)if(at(x,y)){l=std::min(l,x);r=std::max(r,x+1);t=std::min(t,y);b=std::max(b,y+1);}
        if(l>=r)return false;
        out={l,t,r-l,b-t};
        return true;
    }
};
struct Row{std::vector<size_t> words;uint32_t h=0;};
std::vector<Row> rowsOf(const std::vector<Word>& words){
    std::map<uint32_t,Row> byLine;
    for(size_t i=0;i<words.size();++i)byLine[words[i].line].words.push_back(i);
    std::vector<Row> out;
    for(auto& [line,row]:byLine){
        (void)line;
        std::sort(row.words.begin(),row.words.end(),[&](size_t a,size_t b){return words[a].rect.x<words[b].rect.x;});
        std::vector<uint32_t> hs;
        for(size_t i:row.words)hs.push_back(words[i].rect.h);
        row.h=median(hs);
        out.push_back(std::move(row));
    }
    return out;
}
// Something of the reading is in this area already.
bool taken(const std::vector<Word>& words,double x0,double y0,double x1,double y1){
    return std::any_of(words.begin(),words.end(),[&](const Word& w){
        return w.rect.x<x1&&double(w.rect.x)+w.rect.w>x0&&w.rect.y<y1&&double(w.rect.y)+w.rect.h>y0;});
}

// The OCR leaves out the last short word of a faint line now and then ("RESOURCEFULNESS IS") although it reads it when it is shown that
// line alone: a line with letters after its end that nobody read is read once more by itself.
void finishLines(const Crop& crop,std::vector<Word>& words,const Engine& engine,uint32_t maxDim,bool english){
    int left=6; // lines read again at most (a few milliseconds each)
    std::vector<Word> added;
    for(const auto& row:rowsOf(words)){
        if(!left)break;
        const auto& last=words[row.words.back()];
        const uint32_t h=row.h,end=last.rect.x+last.rect.w;
        if(h<14||core(last.text).size()<2||last.rect.h>h*3/2)continue;
        const uint32_t x0=end+h/3,x1=std::min(crop.w,end+h*9/4),y0=last.rect.y,y1=std::min(crop.h,last.rect.y+last.rect.h);
        if(x1<x0+h/2||taken(words,x0,y0,x1,y1))continue;
        Ink ink{crop};Rect found;
        if(!ink.measure(last.rect)||!ink.box(x0,y0,x1,y1,found)||found.h*10<h*6||found.x>=end+h*3/2)continue;
        --left;
        const uint32_t startX=words[row.words.front()].rect.x;
        const uint32_t cx0=startX>h?startX-h:0,cx1=std::min(crop.w,end+h*8),cy0=y0>h*2/5?y0-h*2/5:0,cy1=std::min(crop.h,y1+h*2/5);
        Crop line;line.w=cx1-cx0;line.h=cy1-cy0;line.rgba.resize(size_t(line.w)*line.h*4);
        for(uint32_t y=0;y<line.h;++y)
            std::copy_n(crop.rgba.begin()+std::ptrdiff_t((size_t(cy0+y)*crop.w+cx0)*4),size_t(line.w)*4,line.rgba.begin()+std::ptrdiff_t(size_t(y)*line.w*4));
        for(auto& w:recognizeWith(line,Prep::Brightest,engine,maxDim,english)){
            w.rect.x+=cx0;w.rect.y+=cy0;w.line=last.line;
            const auto [g,b]=quality({w},english);
            if(b||g<2||w.rect.x<end||w.rect.h*2<h||w.rect.h*2>h*3)continue;
            if(taken(words,w.rect.x,w.rect.y,double(w.rect.x)+w.rect.w,double(w.rect.y)+w.rect.h))break;
            if(double(w.rect.x)-(added.empty()||added.back().line!=w.line?double(end):double(added.back().rect.x)+added.back().rect.w)>1.8*h)break;
            added.push_back(std::move(w));
        }
    }
    words.insert(words.end(),added.begin(),added.end());
}

// A long word now and then comes out in pieces that are no words ("recon) Ille nded" for "recommended"), as a line of its own beside the
// rest of the sentence. The pieces are read once more by themselves; whole words take their place.
void mendTornWords(const Crop& crop,std::vector<Word>& words,const Engine& engine,uint32_t maxDim,bool english){
    int left=4;
    auto isBroken=[&](const Word& w){
        if(core(w.text).size()<2)return false;
        if(w.text.find_first_of(L"{}|\\")!=std::wstring::npos)return true;
        // a bracket without its partner on the line ("(see the map)" is fine)
        for(const auto& [open,close]:{std::pair{L'(',L')'},std::pair{L'[',L']'}}){
            if(w.text.find(open)==std::wstring::npos&&w.text.find(close)==std::wstring::npos)continue;
            int balance=0;
            for(const auto& o:words)if(o.line==w.line)for(wchar_t c:o.text)balance+=c==open?1:c==close?-1:0;
            if(balance)return true;
        }
        return false;
    };
    for(size_t i=0;i<words.size()&&left;++i){
        if(!isBroken(words[i])||words[i].rect.h<10)continue;
        const uint32_t line=words[i].line;
        uint32_t x0=words[i].rect.x,x1=x0+words[i].rect.w,y0=words[i].rect.y,y1=y0+words[i].rect.h;
        std::vector<size_t> pieces{i};
        for(bool grown=true;grown;){ // the pieces beside it: nearer than a space between words
            grown=false;
            for(size_t k=0;k<words.size();++k){
                const auto& r=words[k].rect;
                if(words[k].line!=line||std::find(pieces.begin(),pieces.end(),k)!=pieces.end())continue;
                const double beside=0.6*(y1-y0);
                if(double(r.x)>x1+beside||double(r.x)+r.w+beside<x0)continue;
                pieces.push_back(k);grown=true;
                x0=std::min(x0,r.x);x1=std::max(x1,r.x+r.w);y0=std::min(y0,r.y);y1=std::max(y1,r.y+r.h);
            }
        }
        const uint32_t h=y1-y0;
        if(x1-x0<2*h)continue;
        --left;
        const uint32_t cx0=x0>h?x0-h:0,cx1=std::min(crop.w,x1+h),cy0=y0>h/2?y0-h/2:0,cy1=std::min(crop.h,y1+h/2);
        Crop area;area.w=cx1-cx0;area.h=cy1-cy0;area.rgba.resize(size_t(area.w)*area.h*4);
        for(uint32_t y=0;y<area.h;++y)
            std::copy_n(crop.rgba.begin()+std::ptrdiff_t((size_t(cy0+y)*crop.w+cx0)*4),size_t(area.w)*4,area.rgba.begin()+std::ptrdiff_t(size_t(y)*area.w*4));
        std::vector<Word> better;
        uint32_t covered=0;bool fine=true;
        for(auto& w:recognizeWith(area,Prep::Brightest,engine,maxDim,english)){
            w.rect.x+=cx0;w.rect.y+=cy0;w.line=line;
            const uint32_t from=std::max(w.rect.x,x0),to=std::min(w.rect.x+w.rect.w,x1);
            if(to<=from||(to-from)*2<w.rect.w)continue; // a neighbour at the edge
            const auto [g,b]=quality({w},english);
            if(b||g<2)fine=false;
            covered+=to-from;
            better.push_back(std::move(w));
        }
        if(!fine||better.empty()||covered*10<(x1-x0)*7||better.size()>=pieces.size()+1)continue;
        std::sort(pieces.begin(),pieces.end());
        for(size_t k=pieces.size();k-->0;)words.erase(words.begin()+std::ptrdiff_t(pieces[k]));
        words.insert(words.end(),better.begin(),better.end());
        std::stable_sort(words.begin(),words.end(),[](const Word& a,const Word& b){return a.line!=b.line?a.line<b.line:a.rect.x<b.rect.x;});
        i=size_t(-1); // (from the start: the places have changed; `left` ends it)
    }
}

// The dash or dot at the start of a list's entry: too small for the OCR, which hardly ever reports it. Found in the picture, left of a
// line's first word: one small mark by itself at the middle of the letters' height.
void addListMarks(const Crop& crop,std::vector<Word>& words){
    std::vector<Word> added;
    for(const auto& row:rowsOf(words)){
        const auto& first=words[row.words.front()];
        const uint32_t h=row.h;
        if(h<12||core(first.text).size()<1||listMark(first.text))continue;
        const uint32_t reach=h*13/5,x1=first.rect.x>h/4?first.rect.x-h/4:0,x0=first.rect.x>reach?first.rect.x-reach:0;
        const uint32_t y0=first.rect.y,y1=std::min(crop.h,first.rect.y+std::min(first.rect.h,h*5/4));
        if(x1<x0+h||taken(words,x0,y0,x1,y1))continue;
        Ink ink{crop};Rect m;
        if(!ink.measure(first.rect)||!ink.box(x0,y0,x1,y1,m))continue;
        const double middle=(m.y+m.h/2.0-y0)/h;
        const bool dash=m.w*4>=h&&m.w<=h&&m.h*3<=h&&m.w>=m.h*3/2,dot=m.w*8>=h&&m.w*2<=h&&m.h*2<=h&&m.w<=m.h*3/2&&m.h<=m.w*3/2;
        if(!(dash||dot)||middle<0.35||middle>0.8||m.x<=x0+1||m.x+m.w+1>=x1)continue;
        added.push_back({dash?L"-":L"\u2022",m,first.line});
    }
    words.insert(words.end(),added.begin(),added.end());
    if(!added.empty())std::stable_sort(words.begin(),words.end(),[](const Word& a,const Word& b){return a.line!=b.line?a.line<b.line:a.rect.x<b.rect.x;});
}
} // namespace

// White letters over a picture (a scene, not a dark box): how bright the picture between the letters is, over the words of a reading.
static bool overPicture(const Crop& crop,const std::vector<Word>& words){
    std::vector<uint32_t> between;
    for(const auto& w:words)for(uint32_t y=w.rect.y;y<std::min(crop.h,w.rect.y+w.rect.h);y+=3)for(uint32_t x=w.rect.x;x<std::min(crop.w,w.rect.x+w.rect.w);x+=3){
        const uint8_t* p=&crop.rgba[(size_t(y)*crop.w+x)*4];
        if(prepValue(Prep::White,p[0],p[1],p[2])==0)between.push_back(std::max({p[0],p[1],p[2]}));
    }
    return between.size()>=50&&median(std::move(between))>=50;
}
// Two words of one line with room for more than one word between them: something there was not read.
static bool hasHole(const std::vector<Word>& words){
    for(const auto& a:words){
        const Word* next=nullptr;
        for(const auto& b:words){
            if(b.rect.x<=a.rect.x||shared(a.rect.y,a.rect.h,b.rect.y,b.rect.h)<0.5*std::min(a.rect.h,b.rect.h))continue;
            if(!next||b.rect.x<next->rect.x)next=&b;
        }
        if(!next)continue;
        const double gap=double(next->rect.x)-(double(a.rect.x)+a.rect.w);
        if(gap>2.0*a.rect.h&&gap<12.0*a.rect.h)return true;
    }
    return false;
}

Reading recognize(const Crop& crop,const Engine& engine,uint32_t maxDim,bool english,bool together){
    auto read=[&](Prep mode){return dropJunk(recognizeWith(crop,mode,engine,maxDim,english));};
    auto readSmaller=[&]{
        constexpr double k=0.75;
        const auto lesser=shrunk(crop,k);
        auto words=recognizeWith(lesser,Prep::Brightest,engine,maxDim,english);
        const double sx=double(crop.w)/lesser.w,sy=double(crop.h)/lesser.h;
        for(auto& w:words)w.rect={uint32_t(w.rect.x*sx),uint32_t(w.rect.y*sy),uint32_t(std::ceil(w.rect.w*sx)),uint32_t(std::ceil(w.rect.h*sy))};
        return dropJunk(std::move(words));
    };
    // Together: three looks a whole picture usually takes run at the same time (a future of std::async waits in its destructor, also when
    // the engine throws).
    std::future<std::vector<Word>> smallerAhead,whiteAhead;
    if(together){
        smallerAhead=std::async(std::launch::async,readSmaller);
        whiteAhead=std::async(std::launch::async,read,Prep::White);
    }
    auto readWhite=[&]{return whiteAhead.valid()?whiteAhead.get():read(Prep::White);};
    std::vector<std::vector<Word>> readings;
    readings.push_back(read(Prep::Brightest));
    // (characters are put into rows by where they are: the order they are reported in says nothing about how good the reading is)
    auto outOfOrder=[&](const std::vector<Word>& words){return (english||!hasCjk(words))&&wordsOutOfOrder(words);};
    std::vector<uint32_t> heights;
    for(const auto& w:readings[0])heights.push_back(w.rect.h);
    // Text large enough to be read at three quarters of its size: that is the second look (cheaper, and as good as the first).
    // Else the near-white and strongly coloured pixels only.
    const bool large=heights.size()>=3&&median(heights)>=20;
    readings.push_back(!large?read(Prep::WhiteOrColour):together?smallerAhead.get():readSmaller());
    auto merged=mergeReadings(readings,english);
    const bool nothing=readings[0].empty()&&readings[1].empty();
    // (a band of the picture is quick to read: always looked at a third time; the whole picture only when there is a reason)
    const bool band=large&&size_t(crop.w)*crop.h<=3000000;
    size_t lead=SIZE_MAX;
    if(merged.unsupported||band||(large&&hasHole(merged.words))||readings[0].empty()!=readings[1].empty()||outOfOrder(readings[0])||nothing){
        // The two disagree: a third look decides. (The outline search is made for an area of about one line: over a whole picture it finds
        // nothing, so there the near-white pixels are read.)
        const bool line=!large||(crop.h<240&&nothing);
        auto third=line?read(Prep::Outlined):readWhite();
        if(!outOfOrder(third))readings.push_back(std::move(third));
        if(outOfOrder(readings[0])&&!outOfOrder(readings.back())&&!readings.back().empty())std::swap(readings[0],readings.back());
        if(!line&&readings.size()==3){
            // White subtitles over a scene: this look sees nothing but the letters, the others see them in front of everything else.
            const auto [firstGood,firstBad]=quality(readings[0],english);
            const auto [g,b]=quality(readings[2],english);
            (void)firstBad;
            if(b==0&&g>=8&&g*10>=firstGood*9&&overPicture(crop,readings[2]))lead=2;
        }
        merged=mergeReadings(readings,english,lead);
        // still words that only one look has: the coloured letters too
        if(!line&&lead==SIZE_MAX&&merged.agreement<0.9){
            auto fourth=read(Prep::WhiteOrColour);
            if(!outOfOrder(fourth)){readings.push_back(std::move(fourth));merged=mergeReadings(readings,english);}
        }
    }
    mendTornWords(crop,merged.words,engine,maxDim,english);
    finishLines(crop,merged.words,engine,maxDim,english);
    fixBarlessT(crop,merged.words);
    addListMarks(crop,merged.words);
    return {std::move(merged.words),merged.agreement>=0.85};
}

std::vector<Word> centeredWords(const std::vector<Word>& words,double cropX,double frameW){
    if(words.empty()||frameW<=0)return {};
    std::vector<uint32_t> hs;
    for(const auto& w:words)hs.push_back(w.rect.h);
    const double gap=std::max(double(median(hs))*3.0,24.0);
    // columns: runs of words (by x) with no gap wider than `gap` between them
    std::vector<size_t> order(words.size());
    std::iota(order.begin(),order.end(),size_t(0));
    std::stable_sort(order.begin(),order.end(),[&](size_t a,size_t b){return words[a].rect.x<words[b].rect.x;});
    struct Column{double x0,x1;std::vector<size_t> members;};
    std::vector<Column> cols;
    for(size_t i:order){
        const double x0=words[i].rect.x,x1=double(words[i].rect.x)+words[i].rect.w;
        if(!cols.empty()&&x0<=cols.back().x1+gap){
            cols.back().x1=std::max(cols.back().x1,x1);
            cols.back().members.push_back(i);
        }else cols.push_back({x0,x1,{i}});
    }
    // side panels first: with more than one column, a column whose middle is far from
    // the picture's (a quarter of its width) is not part of a subtitle
    if(cols.size()>1){
        std::erase_if(cols,[&](const Column& c){return std::abs((cropX+(c.x0+c.x1)/2.0)/frameW-0.5)>0.25;});
        if(cols.empty())return {};
    }
    for(;;){
        const double x0=cols.front().x0;
        double x1=0;
        for(const auto& c:cols)x1=std::max(x1,c.x1);
        const double cx=(cropX+(x0+x1)/2.0)/frameW;
        // Veyra: a block across the middle of the picture is a subtitle too when it is a
        // little off-centre (a few words the OCR missed at one end, a game that does not
        // centre its lines exactly). VI Translator's 4% suits GTA VI's exactly centred lines.
        const bool across=(cropX+x0)/frameW<0.47&&(cropX+x1)/frameW>0.53;
        if(std::abs(cx-0.5)<=0.04||(across&&std::abs(cx-0.5)<=0.15)){
            std::vector<bool> keep(words.size(),false);
            for(const auto& c:cols)for(size_t i:c.members)keep[i]=true;
            std::vector<Word> out;
            for(size_t i=0;i<words.size();++i)if(keep[i])out.push_back(words[i]);
            return out;
        }
        if(cols.size()<=1)return {};
        if(cx>0.5)cols.pop_back();else cols.erase(cols.begin());
    }
}

std::wstring fixContractions(const std::wstring& text){
    static const std::pair<const wchar_t*,const wchar_t*> fixes[]={
        {L"cmon",L"c'mon"},{L"im",L"i'm"},{L"ive",L"i've"},{L"youre",L"you're"},{L"youve",L"you've"},
        {L"youll",L"you'll"},{L"theyre",L"they're"},{L"theyve",L"they've"},{L"theyll",L"they'll"},
        {L"weve",L"we've"},{L"dont",L"don't"},{L"doesnt",L"doesn't"},{L"didnt",L"didn't"},{L"cant",L"can't"},
        {L"wont",L"won't"},{L"isnt",L"isn't"},{L"arent",L"aren't"},{L"wasnt",L"wasn't"},{L"werent",L"weren't"},
        {L"wouldnt",L"wouldn't"},{L"couldnt",L"couldn't"},{L"shouldnt",L"shouldn't"},{L"havent",L"haven't"},
        {L"hasnt",L"hasn't"},{L"aint",L"ain't"},{L"thats",L"that's"},{L"whats",L"what's"},{L"hes",L"he's"},
        {L"shes",L"she's"},{L"theres",L"there's"},{L"heres",L"here's"},{L"wheres",L"where's"},{L"whos",L"who's"},
        {L"yall",L"y'all"},
        // letters of monospaced game fonts read as others that make no word: r as p, w as u
        {L"youp",L"your"},{L"oup",L"our"},{L"hepe",L"here"},{L"wepe",L"were"},{L"thepe",L"there"},{L"evepy",L"every"},
        {L"uill",L"will"},{L"uith",L"with"},{L"uhat",L"what"},{L"uhen",L"when"},
    };
    std::vector<std::wstring> words;
    {
        size_t at=0;
        for(;;){
            const size_t next=text.find(L' ',at);
            words.push_back(text.substr(at,next==std::wstring::npos?std::wstring::npos:next-at));
            if(next==std::wstring::npos)break;
            at=next+1;
        }
    }
    std::vector<std::wstring> out;
    out.reserve(words.size());
    for(size_t i=0;i<words.size();++i){
        const auto& w=words[i];
        size_t start=0;
        while(start<w.size()&&!isAlnum(w[start]))++start;
        size_t end=w.size();
        while(end>start&&!isAlnum(w[end-1]))--end;
        const std::wstring pre=w.substr(0,start),core=w.substr(start,end-start),post=w.substr(end);
        const std::wstring lower=lowered(core);
        std::wstring fixed;
        for(const auto& [from,to]:fixes)if(lower==from){fixed=to;break;}
        if(fixed.empty()&&lower==L"were"){
            bool nextIng=false;
            if(i+1<words.size()){
                const auto n=lowered(trimMatches(words[i+1],[](wchar_t c){return !isLetter(c);}));
                nextIng=n.size()>=3&&n.compare(n.size()-3,3,L"ing")==0;
            }
            // a clause starts here: the line's start, or after , . ! ? ; :
            const bool clauseStart=i==0||(!words[i-1].empty()&&contains(L",.!?;:",words[i-1].back()));
            if(nextIng&&clauseStart)fixed=L"we're";
        }
        if(fixed.empty()&&lower==L"wilt"&&i>0){
            // "you will" in a font whose l ends in a curl; none of these goes with "wilt"
            const auto before=lowered(trimMatches(words[i-1],[](wchar_t c){return !isLetter(c);}));
            for(const auto* who:{L"i",L"you",L"he",L"she",L"it",L"we"})if(before==who)fixed=L"will";
        }
        if(fixed.empty()){out.push_back(w);continue;}
        // keep the capital ("Cmon" -> "C'mon"); "I'm" is always capital
        const bool shouted=core.size()>1&&std::all_of(core.begin(),core.end(),isUpper)&&i>0&&!words[i-1].empty()&&isLower(words[i-1].back());
        if((!core.empty()&&isUpper(core[0])&&!shouted)||fixed.rfind(L"i'",0)==0)fixed[0]=toUpper(fixed[0]);
        out.push_back(pre+fixed+post);
    }
    return join(out);
}

bool looksLikeWords(const std::wstring& text){
    static const wchar_t* const noVowelOk[]={L"mr",L"mrs",L"ms",L"dr",L"st",L"jr",L"hmm",L"hm",L"mm",L"shh",L"sh",L"psst",L"pst",L"brr",L"grr",L"pfft"};
    auto plausible=[](const std::wstring& w){
        const auto lower=lowered(w);
        for(const auto* ok:noVowelOk)if(lower==ok)return true;
        if(w.size()<=5&&std::all_of(w.begin(),w.end(),isUpper))return true; // "LSPD"
        // accented letters count as vowels
        auto vowel=[](wchar_t c){return contains(L"aeiouy",c)||c>=128;};
        const bool hasVowel=std::any_of(lower.begin(),lower.end(),vowel);
        int run=0;bool longRun=false;
        for(wchar_t c:lower){run=vowel(c)?0:run+1;if(run>=6)longRun=true;}
        // "ulnJiJl": lowercase then a capital inside the word
        bool oddCaps=false;
        for(size_t i=2;i<w.size();++i)if(isLower(w[i-1])&&isUpper(w[i]))oddCaps=true;
        return hasVowel&&!longRun&&!oddCaps;
    };
    std::vector<std::wstring> words;
    std::wstring cur;
    auto flush=[&]{
        const auto t=trimMatches(cur,[](wchar_t c){return c==L'\'';});
        if(!t.empty()&&std::all_of(t.begin(),t.end(),[](wchar_t c){return isLetter(c)||c==L'\'';}))words.push_back(t);
        cur.clear();
    };
    for(wchar_t c:text){
        if(isSpace(c)||contains(L".,!?;:\"()[]…-–—",c))flush();
        else cur.push_back(c);
    }
    flush();
    return words.empty()||std::any_of(words.begin(),words.end(),plausible);
}

std::wstring clean(const std::vector<Word>& words,bool english){
    std::vector<std::wstring> parts;
    for(const auto& piece:splitWhitespace(textOf(words)))parts.push_back(english?splitGlued(piece):piece);
    const auto text=join(parts);
    const size_t letters=size_t(std::count_if(text.begin(),text.end(),isLetter));
    const size_t total=std::max<size_t>(text.size(),1);
    const size_t minimum=english?4:2;
    if(letters>=minimum&&double(letters)/double(total)>0.5)return english?fixContractions(text):text;
    return {};
}

// Of two reads of one line: more letters in ordinary words, or (as good as that) the one that has the full stop at its end.
namespace {bool endsSentence(const std::wstring& t);}
static bool cleaner(const std::wstring& now,const std::wstring& before){
    const int a=textScore(now),b=textScore(before);
    return a>b||(a+2>=b&&endsSentence(now)&&!endsSentence(before));
}

// A whole line of a dialogue, read well, that something else (or nothing) took the place of before it settled: it was said all the same.
static bool saidLine(const std::wstring& line,const std::wstring& next){
    return !line.empty()&&!partialOf(line,next)&&!partialOf(next,line)&&wordCount(line)>=3&&endsSentence(line)&&looksLikeWords(line);
}
bool LineTracker::pass(const std::wstring& next){
    if(!good_||similarAtLeast(candidate_,current_,0.6)||!saidLine(candidate_,next))return false;
    passed_.push_back(candidate_);++passedCount_;
    if(passed_.size()>4)passed_.erase(passed_.begin());
    good_=false;
    return true;
}

bool LineTracker::feed(const std::wstring& text,bool sure,int64_t now){
    if(!text.empty()){
        lastSeen_=now;
        bool isNew=false;
        alike_=similarAtLeast(text,candidate_,0.9)?alike_+1:0;
        bool passedOne=false;
        if(!similar(text,candidate_)){passedOne=!similarAtLeast(text,candidate_,0.6)&&pass(text);candidate_=text;candidateSince_=now;good_=sure;isNew=true;}
        else if(!similar(candidate_,current_)&&cleaner(text,candidate_))candidate_=text; // (still fading in: the cleanest read of it)
        const int64_t wait=sure||alike_>=2?stableMs:stableMs*3; // (three reads alike are as good as a sure one)
        const bool settled=!isNew&&candidateSince_>=0&&now-candidateSince_>=wait;
        if(settled&&!similar(candidate_,current_)){current_=candidate_;return true;}
        return passedOne;
    }
    if(lastSeen_<0||now-lastSeen_<=clearAfterMs)return false;
    if(!current_.empty()){
        // the text is gone, not just one blink of the OCR
        pass({});
        current_.clear();candidate_.clear();candidateSince_=-1;
        return true;
    }
    // text that came and went before it was ever shown: a line of a dialogue is passed on, anything else is forgotten
    const bool passedOne=pass({});
    candidate_.clear();candidateSince_=-1;
    return passedOne;
}

void LineTracker::reset(){alike_=0;candidate_.clear();current_.clear();candidateSince_=lastSeen_=-1;}


// ---- Text blocks ----
namespace {
struct LineBox {
    std::vector<size_t> words; // indices into the input, left to right
    double x0=0,y0=0,x1=0,y1=0,h=0; // y0,y1: the middle of the words' tops and bottoms
    double top=0,bottom=0;          // the whole line with its ascenders and descenders
    size_t tokens=0; // words on the line
    bool bullet=false; // starts with a list mark: a paragraph of its own begins here
    std::wstring text;
};
// A mark at the start of a line that begins a new entry ("> To those who...").
bool listMark(const std::wstring& t){return t.size()==1&&contains(L">\u00BB\u203A\u2022\u00B7*-\u2013\u2014",t[0]);}
// A mark between two words of a sentence ("the Hospital - you will fall", "Tom & I").
bool joinMark(const std::wstring& t){return t.size()==1&&contains(L"-\u2013\u2014&+",t[0]);}
bool endsSentence(const std::wstring& t){
    size_t n=t.size();
    if(n&&contains(L"\u300D\u300F",t[n-1]))return true; // (what somebody says in Japanese ends with its bracket, mostly without a full stop)
    while(n&&contains(L"\"'\u201D\u2019)]",t[n-1]))--n;
    return n&&contains(L".!?:\u2026\u3002\uFF01\uFF1F",t[n-1]);
}
bool startsLower(const std::wstring& t){for(wchar_t c:t)if(isAlnum(c))return isLower(c);return false;}
double clamp01(double v){return v<0?0:v>1?1:v;}
} // namespace

float blockIou(const Block& a,const Block& b){
    const float ix=std::min(a.u1,b.u1)-std::max(a.u0,b.u0),iy=std::min(a.v1,b.v1)-std::max(a.v0,b.v0);
    if(ix<=0||iy<=0)return 0;
    const float inter=ix*iy;
    const float uni=(a.u1-a.u0)*(a.v1-a.v0)+(b.u1-b.u0)*(b.v1-b.v0)-inter;
    return uni>0?inter/uni:0;
}

double blockPriority(const Block& block){
    const double area=std::max(0.0,double(block.u1-block.u0))*std::max(0.0,double(block.v1-block.v0));
    const double cu=(double(block.u0)+block.u1)/2-0.5,cv=(double(block.v0)+block.v1)/2-0.5;
    return area*(1.5-std::min(1.0,std::sqrt(cu*cu+cv*cv)));
}

// ---- Blocks of Japanese and Chinese ----
namespace {
struct CharLine {
    std::vector<Word> chars; // left to right
    double x0=0,x1=0,y0=0,y1=0,h=0;
    std::wstring text;
    size_t letters=0;
    bool label=false; // a button's icon stands before it: it does not go on from what is left of it
};
// The box of a line, and its text: a space only between two Latin words, or where the line has a wide gap.
void measureLine(CharLine& l){
    std::stable_sort(l.chars.begin(),l.chars.end(),[](const Word& a,const Word& b){return a.rect.x<b.rect.x;});
    std::vector<uint32_t> hs,tops,bottoms;
    auto full=[](const Word& w){return std::any_of(w.text.begin(),w.text.end(),isAlnum)&&!(w.text.size()==1&&flat(w.text[0]));};
    const bool any=std::any_of(l.chars.begin(),l.chars.end(),full);
    for(const auto& w:l.chars)if(!any||full(w)){hs.push_back(w.rect.h);tops.push_back(w.rect.y);bottoms.push_back(w.rect.y+w.rect.h);}
    l.h=median(hs);
    // small kana and flat characters stand lower or higher than the others: the line is as tall as most of the tall ones
    std::sort(tops.begin(),tops.end());std::sort(bottoms.begin(),bottoms.end());
    l.y0=tops[tops.size()/5];l.y1=bottoms[bottoms.size()-1-bottoms.size()/5];
    for(size_t i=0;i<l.chars.size();++i){
        if(l.chars[i].text.size()!=1)continue;
        auto katakana=[&](size_t k){return k<l.chars.size()&&!l.chars[k].text.empty()&&isKatakana(l.chars[k].text[0]);};
        auto& c=l.chars[i].text[0];
        if(i&&katakana(i-1)&&(katakana(i+1)||(flat(c)&&c!=L'\u4E00')))c=asKatakana(c);
    }
    // one long vowel mark that two readings have at slightly different places
    for(size_t i=1;i<l.chars.size();){
        const auto &a=l.chars[i-1],&b=l.chars[i];
        const bool twice=a.text==L"\u30FC"&&b.text==a.text&&(b.rect.x+b.rect.w/2.0)-(a.rect.x+a.rect.w/2.0)<0.7*l.h;
        if(twice)l.chars.erase(l.chars.begin()+std::ptrdiff_t(i));else ++i;
    }
    l.text.clear();l.letters=0;
    double end=0;
    for(const auto& w:l.chars){
        const auto t=trimSpace(w.text);
        const double gap=double(w.rect.x)-end;
        if(!l.text.empty()&&!t.empty()){
            const bool mark=(isCjk(l.text.back())&&!isCjkLetter(l.text.back()))||(isCjk(t.front())&&!isCjkLetter(t.front())); // (it has half its square empty)
            const bool number=asciiDigit(l.text.back())&&asciiDigit(t.front())&&gap<0.9*l.h; // (full-width digits are reported one by one)
            if((!isCjk(l.text.back())&&!isCjk(t.front())&&!number)||gap>(mark?1.6:0.9)*l.h)l.text+=L' ';
        }
        l.text+=t;
        end=std::max(end,double(w.rect.x)+w.rect.w);
    }
    l.x0=l.chars.front().rect.x;l.x1=end;
    l.letters=size_t(std::count_if(l.text.begin(),l.text.end(),isLetter));
}
bool cjkPause(const std::wstring& t){return std::any_of(t.begin(),t.end(),[](wchar_t c){return contains(L"\u3001\u3002\uFF0C\uFF01\uFF1F!?\u2026",c);});}

std::vector<Block> groupCharacters(const std::vector<Word>& read,const FrameMap& map,size_t maxBlocks,size_t loneLetters,size_t requestBytes){
    if(!(map.frameW>0)||!(map.frameH>0)||!(map.scale>0)||!maxBlocks)return {};
    // Rows: by where the characters are (the OCR now and then takes a column of short labels for one line).
    std::map<uint32_t,std::vector<Word>> byLine;
    for(const auto& w:read)if(!trimSpace(w.text).empty()&&w.rect.h&&w.rect.w)byLine[w.line].push_back(w);
    std::vector<CharLine> pieces;
    for(auto& [number,members]:byLine){
        (void)number;
        std::stable_sort(members.begin(),members.end(),[](const Word& a,const Word& b){return sizeOf(a.rect)>sizeOf(b.rect);}); // (the marks find their row last)
        std::vector<std::vector<Word>> rows;
        for(auto& w:members){
            const auto row=std::find_if(rows.begin(),rows.end(),[&](const auto& x){
                return std::any_of(x.begin(),x.end(),[&](const Word& o){return sameRow(o.rect,w.rect);});});
            if(row==rows.end())rows.push_back({std::move(w)});else row->push_back(std::move(w));
        }
        for(auto& row:rows){
            std::stable_sort(row.begin(),row.end(),[](const Word& a,const Word& b){return a.rect.x<b.rect.x;});
            std::vector<uint32_t> sizes;
            for(const auto& w:row)sizes.push_back(w.rect.h);
            const double gap=std::max(2.5*double(median(sizes)),12.0);
            CharLine cur;double end=0;
            auto flush=[&]{if(!cur.chars.empty()){measureLine(cur);pieces.push_back(std::move(cur));}cur=CharLine{};};
            for(size_t i=0;i<row.size();++i){
                auto& w=row[i];
                // The picture of a button before what it does ("\u24B7 \u623B\u308B"): it is no text, and the next label begins there.
                const wchar_t c=w.text.size()==1?w.text[0]:L' ';
                const bool alone=(!i||!asciiAlnum(row[i-1].text.empty()?L' ':row[i-1].text.back()))&&(i+1>=row.size()||!asciiAlnum(row[i+1].text.empty()?L' ':row[i+1].text.front()));
                if((c>=0x2460&&c<=0x24FF)||(alone&&((asciiAlnum(c)&&!contains(L"MWmw",c))||c==L'\u3007')&&w.rect.w*10>=w.rect.h*9&&w.rect.h>median(sizes))){flush();cur.label=true;continue;}
                if(!cur.chars.empty()&&double(w.rect.x)>end+gap)flush();
                end=cur.chars.empty()?double(w.rect.x)+w.rect.w:std::max(end,double(w.rect.x)+w.rect.w);
                cur.chars.push_back(std::move(w));
            }
            flush();
        }
    }
    std::stable_sort(pieces.begin(),pieces.end(),[](const CharLine& a,const CharLine& b){return a.x0<b.x0;});
    std::vector<CharLine> lines;
    for(auto& p:pieces){
        CharLine* host=nullptr;
        if(!p.label)for(auto& l:lines){
            const double both=std::min(l.y1,p.y1)-std::max(l.y0,p.y0),smaller=std::min(l.h,p.h),larger=std::max(l.h,p.h),gap=p.x0-l.x1;
            if(both<0.6*std::min(l.y1-l.y0,p.y1-p.y0)||larger>1.4*smaller||gap>1.8*smaller||gap<-0.5*smaller)continue;
            host=&l;break;
        }
        if(host){host->chars.insert(host->chars.end(),p.chars.begin(),p.chars.end());measureLine(*host);}
        else lines.push_back(std::move(p));
    }
    // Furigana: small kana right above a line, that say how its characters are read.
    std::vector<bool> ruby(lines.size(),false);
    for(size_t i=0;i<lines.size();++i){
        const auto& s=lines[i];
        if(!std::all_of(s.text.begin(),s.text.end(),[](wchar_t c){return isKana(c)||isSpace(c)||!isAlnum(c);}))continue;
        for(const auto& l:lines){
            if(&l==&s||s.h>0.65*l.h||s.x0<l.x0-0.6*l.h||s.x1>l.x1+0.6*l.h)continue;
            const double gap=l.y0-s.y1;
            if(gap>-0.4*s.h&&gap<0.5*l.h){ruby[i]=true;break;}
        }
    }
    {size_t k=0;std::erase_if(lines,[&](const CharLine&){return ruby[k++];});}
    for(auto& l:lines){
        // a line does not start with one of these: a speck, a bullet, a cursor
        bool cut=false;
        while(l.chars.size()>1&&std::none_of(l.chars.front().text.begin(),l.chars.front().text.end(),isAlnum)&&
              !contains(L"\u300C\u300E\u3010\u3008\u300A\u3014\uFF08(\"\u201C\u2026",l.chars.front().text[0])){l.chars.erase(l.chars.begin());cut=true;}
        while(l.chars.size()>1&&l.chars.front().text.size()==1&&l.chars.front().text[0]==L'\u30FC'){l.chars.erase(l.chars.begin());cut=true;}
        // an opening bracket nothing closes, on a short line: the edge of a frame
        if(l.chars.size()>1&&l.chars.size()<8&&l.chars.front().text.size()==1&&contains(L"\u3010\u3014\u3008\u300A\uFF08(",l.chars.front().text[0])&&
           std::none_of(l.text.begin(),l.text.end(),[](wchar_t c){return contains(L"\u3011\u3015\u3009\u300B\uFF09)",c);})){l.chars.erase(l.chars.begin());cut=true;}
        if(auto& t=l.chars.front().text;t.size()>1&&flat(t[0])&&t[0]!=L'\u4E00'&&t[0]!=L'\u30FC'){t.erase(0,1);cut=true;} // ("-10\u5E74")
        if(cut)measureLine(l);
    }
    std::erase_if(lines,[](const CharLine& l){return !l.letters;});
    if(lines.empty())return {};
    std::stable_sort(lines.begin(),lines.end(),[](const CharLine& a,const CharLine& b){return a.y0<b.y0;});
    std::vector<size_t> parent(lines.size());
    std::iota(parent.begin(),parent.end(),size_t(0));
    auto root=[&](size_t i){while(parent[i]!=i){parent[i]=parent[parent[i]];i=parent[i];}return i;};
    auto across=[](const CharLine& a,const CharLine& b){return std::min(a.x1,b.x1)-std::max(a.x0,b.x0);};
    for(size_t i=0;i<lines.size();++i)for(size_t j=i+1;j<lines.size();++j){
        const auto& a=lines[i];const auto& b=lines[j];
        const double smaller=std::min(a.h,b.h),larger=std::max(a.h,b.h),gapY=b.y0-a.y1;
        if(larger>1.35*smaller||gapY>1.8*smaller||gapY<-0.5*smaller||across(a,b)<0.25*std::min(a.x1-a.x0,b.x1-b.x0))continue;
        bool between=false;
        for(size_t k=i+1;k<j&&!between;++k)between=lines[k].y0>=a.y1-0.5*smaller&&lines[k].y1<=b.y0+0.5*smaller&&across(lines[k],a)>0&&across(lines[k],b)>0;
        if(between)continue;
        // Nothing marks a sentence that goes on (no small first letter, no spaces): a line of a text is long or has punctuation in it; the
        // entries of a menu are short and have none.
        const bool open=!endsSentence(a.text),pause=cjkPause(a.text)||cjkPause(b.text);
        const bool aligned=std::abs(a.x0-b.x0)<1.2*larger||std::abs((a.x0+a.x1)-(b.x0+b.x1))<2.4*larger; // the same left edge, or centred
        const size_t fewer=std::min(a.letters,b.letters),more=std::max(a.letters,b.letters);
        const bool textual=(pause&&more>=5)||fewer>=10;
        const bool full=open&&a.letters>=10&&(a.x1-a.x0)+1.5*smaller>b.x1-b.x0; // it was broken because it was full
        if(!aligned||!((textual&&gapY<=1.3*smaller)||(full&&(pause||fewer>=6)&&gapY<=1.8*smaller)))continue;
        parent[root(j)]=root(i);
    }
    std::map<size_t,std::vector<size_t>> groups;
    for(size_t i=0;i<lines.size();++i)groups[root(i)].push_back(i);
    std::vector<Block> out;
    for(const auto& [id,members]:groups){
        (void)id;
        const size_t kMost=requestBytes,kEnough=requestBytes*3/4;
        std::vector<size_t> part;std::wstring text;
        auto flush=[&]{
            if(part.empty())return;
            Block b;
            double x0=1e18,y0=1e18,x1=-1e18,y1=-1e18;
            std::vector<uint32_t> hs;
            for(size_t li:part){
                const auto& l=lines[li];
                x0=std::min(x0,l.x0);x1=std::max(x1,l.x1);y0=std::min(y0,l.y0);y1=std::max(y1,l.y1);
                hs.push_back(uint32_t(std::lround(l.y1-l.y0)));
                b.words+=uint32_t(l.chars.size());
            }
            const size_t letters=size_t(std::count_if(text.begin(),text.end(),isLetter));
            const size_t solid=size_t(std::count_if(text.begin(),text.end(),[](wchar_t c){return !isSpace(c);}));
            const bool cjk=hasCjk(text);
            // an ornament read as strokes ("\u30C8\u30CB\u4E8C"): numbers do not stand in so short a katakana word
            bool strokes=false;
            if(letters-size_t(std::count(text.begin(),text.end(),L'\u30FC'))<=3)for(size_t i=0;i+1<text.size();++i)strokes=strokes||(isKatakana(text[i])&&contains(/* i18n: bilingual */ L"\u4E00\u4E8C\u4E09",text[i+1]));
            // parts of characters that are no text by themselves: the ornaments of a frame
            const bool parts=letters<=10&&std::any_of(text.begin(),text.end(),[](wchar_t c){return contains(/* i18n: bilingual */ L"\u51AB\u5196\u4EA0\u51F5\u52F9\u531A\u5369\u53B6\u5902\u5B80\u5DDB\u5E7A\u5EF4\u5EFE\u5F50\u5F61\u5F73\u4E36\u4E85",c);});
            if(part.size()==1&&letters<10)while(!text.empty()&&contains(L"\u3001,",text.back()))text.pop_back();
            // (Latin letters by themselves on such a screen: a button, "HP")
            if(letters>=2&&letters*2>solid&&!strokes&&!parts&&(cjk||(letters>=loneLetters&&looksLikeWords(text)))){
                b.text=text;b.lines=uint32_t(part.size());
                b.u0=float(clamp01((map.cropX+x0*map.scale)/map.frameW));b.v0=float(clamp01((map.cropY+y0*map.scale)/map.frameH));
                b.u1=float(clamp01((map.cropX+x1*map.scale)/map.frameW));b.v1=float(clamp01((map.cropY+y1*map.scale)/map.frameH));
                b.lineH=float(clamp01(double(median(hs))*map.scale/map.frameH));
                if(b.u1>b.u0&&b.v1>b.v0)out.push_back(std::move(b));
            }
            part.clear();text.clear();
        };
        for(size_t li:members){
            const auto& l=lines[li];
            if(!part.empty()&&requestSize(text)+requestSize(l.text)>kMost)flush();
            text=text.empty()?l.text:joinTokens({text,l.text});
            part.push_back(li);
            if(requestSize(text)>=kEnough&&endsSentence(l.text))flush();
        }
        flush();
    }
    std::stable_sort(out.begin(),out.end(),[](const Block& a,const Block& b){return blockPriority(a)>blockPriority(b);});
    if(out.size()>maxBlocks)out.resize(maxBlocks);
    return out;
}
} // namespace

std::vector<Block> groupBlocks(const std::vector<Word>& read,const FrameMap& map,bool english,size_t maxBlocks,size_t loneLetters,size_t requestBytes){
    if(!english&&hasCjk(read))return groupCharacters(read,map,maxBlocks,loneLetters,requestBytes);
    auto words=read;
    // an exclamation mark the OCR reports by itself goes with the word before it
    for(size_t i=0;i<words.size();){
        const auto t=trimSpace(words[i].text);
        Word* before=nullptr;
        if(t==L"!"||t==L"?"||t==L".")for(auto& w:words){
            const double gap=double(words[i].rect.x)-(double(w.rect.x)+w.rect.w);
            if(&w!=&words[i]&&w.line==words[i].line&&gap>-2&&gap<0.8*w.rect.h&&!w.text.empty()&&isAlnum(w.text.back()))before=&w;
        }
        if(!before){++i;continue;}
        before->text+=t;
        before->rect.w=words[i].rect.x+words[i].rect.w-before->rect.x;
        words.erase(words.begin()+std::ptrdiff_t(i));
    }
    if(words.empty()||!(map.frameW>0)||!(map.frameH>0)||!(map.scale>0)||!maxBlocks)return {};
    std::map<uint32_t,std::vector<size_t>> byLine;
    std::vector<bool> mark(words.size(),false);
    for(size_t i=0;i<words.size();++i){
        const auto t=trimSpace(words[i].text);
        if(t.empty()||words[i].rect.h==0)continue;
        mark[i]=listMark(t)||joinMark(t);
        // a button icon read as a letter ("A", "Y"), a bullet or a compass mark is not text: it would stretch the block
        if(english&&t.size()==1&&t!=L"I"&&t!=L"a"&&!asciiDigit(t[0])&&!mark[i]){
            // ("A faint noise", "Press A to jump": a small-lettered word right after it makes it a word of the sentence)
            const auto& r=words[i].rect;
            const bool word=t==L"A"&&std::any_of(words.begin(),words.end(),[&](const Word& n){
                return n.line==words[i].line&&n.rect.x>r.x+r.w&&double(n.rect.x)-(double(r.x)+r.w)<1.2*std::max(r.h,n.rect.h)&&!n.text.empty()&&isLower(n.text[0]);});
            if(!word)continue;
        }
        byLine[words[i].line].push_back(i);
    }
    // pieces of lines; a wide gap inside an OCR line is two columns, not one line
    auto heightOf=[&](const std::vector<size_t>& members){
        std::vector<uint32_t> hs;
        for(size_t i:members)if(!mark[i])hs.push_back(words[i].rect.h);
        if(hs.empty())for(size_t i:members)hs.push_back(words[i].rect.h);
        return median(hs);
    };
    auto measure=[&](LineBox& l){
        std::stable_sort(l.words.begin(),l.words.end(),[&](size_t a,size_t b){return words[a].rect.x<words[b].rect.x;});
        l.h=heightOf(l.words);
        // the line's top and bottom are the middle of its words' tops and bottoms: one tall misread word (a letter
        // read as a lamp or a sign) must not stretch the line into the next one
        std::vector<uint32_t> tops,bottoms;
        l.x0=1e18;l.x1=-1e18;
        for(size_t i:l.words){
            const auto& r=words[i].rect;
            l.x0=std::min(l.x0,double(r.x));l.x1=std::max(l.x1,double(r.x)+r.w);
            if(!mark[i]){tops.push_back(r.y);bottoms.push_back(r.y+r.h);}
        }
        if(tops.empty())for(size_t i:l.words){tops.push_back(words[i].rect.y);bottoms.push_back(words[i].rect.y+words[i].rect.h);}
        l.y0=median(tops);l.y1=median(bottoms);
        l.top=l.y0;l.bottom=l.y1;
        for(size_t i:l.words){
            const auto& r=words[i].rect;
            if(mark[i]||double(r.h)>1.6*l.h)continue;
            l.top=std::min(l.top,double(r.y));l.bottom=std::max(l.bottom,double(r.y)+r.h);
        }
    };
    std::vector<LineBox> pieces;
    for(auto& [number,members]:byLine){
        std::stable_sort(members.begin(),members.end(),[&](size_t a,size_t b){return words[a].rect.x<words[b].rect.x;});
        const double gap=std::max(2.5*double(heightOf(members)),12.0);
        LineBox cur;double end=0;
        auto flush=[&]{if(!cur.words.empty()){measure(cur);pieces.push_back(std::move(cur));}cur=LineBox{};};
        for(size_t i:members){
            const auto& r=words[i].rect;
            if(!cur.words.empty()&&double(r.x)>end+gap)flush();
            end=cur.words.empty()?double(r.x)+r.w:std::max(end,double(r.x)+r.w);
            cur.words.push_back(i);
        }
        flush();
    }
    // the OCR reports one printed line as two when a mark or a wide space is in it: put together again
    std::stable_sort(pieces.begin(),pieces.end(),[](const LineBox& a,const LineBox& b){return a.x0<b.x0;});
    std::vector<LineBox> lines;
    for(auto& p:pieces){
        LineBox* host=nullptr;
        for(auto& l:lines){
            const double both=std::min(l.y1,p.y1)-std::max(l.y0,p.y0),smaller=std::min(l.h,p.h),larger=std::max(l.h,p.h);
            const double gap=p.x0-l.x1;
            if(both<0.6*std::min(l.y1-l.y0,p.y1-p.y0)||larger>1.6*smaller||gap>1.8*smaller||gap<-0.5*smaller)continue;
            host=&l;break;
        }
        if(host){host->words.insert(host->words.end(),p.words.begin(),p.words.end());measure(*host);}
        else lines.push_back(std::move(p));
    }
    for(auto& l:lines){
        // an icon after the text (a "!" that says new) read as a 1: taller than the letters, or after the end of the sentence
        if(l.words.size()>1&&trimSpace(words[l.words.back()].text)==L"1"){
            const auto& one=words[l.words.back()];
            const auto& before=words[l.words[l.words.size()-2]];
            if(endsSentence(before.text)||double(one.rect.h)>1.1*before.rect.h||one.rect.y+0.2*before.rect.h<double(before.rect.y)){l.words.pop_back();measure(l);}
        }
        // marks stay only between two words; one at the start is a list mark (its box is the line's: the translation covers it too)
        while(!l.words.empty()&&mark[l.words.back()]){l.words.pop_back();if(!l.words.empty())measure(l);}
        while(l.words.size()>1&&mark[l.words.front()]){
            const auto t=trimSpace(words[l.words.front()].text);
            const double from=words[l.words.front()].rect.x;
            l.words.erase(l.words.begin());
            measure(l);
            if(listMark(t)){l.bullet=true;l.x0=from;}
        }
        for(size_t i:l.words)if(!mark[i])l.tokens+=std::max<size_t>(1,splitWhitespace(words[i].text).size());
        for(size_t i:l.words){if(!l.text.empty())l.text+=L' ';l.text+=trimSpace(words[i].text);}
    }
    std::erase_if(lines,[&](const LineBox& l){
        if(l.words.empty()||!l.tokens)return true;
        // half a line at the edge of a scrolled list, scenery ("qqTNl(2"): not one word in it, so it must not join the line above
        if(!english||std::count_if(l.text.begin(),l.text.end(),isLetter)<3)return false;
        const bool odd=std::any_of(l.text.begin(),l.text.end(),[](wchar_t c){return contains(L"\\()|{}=~_",c);});
        const bool words1=std::any_of(l.words.begin(),l.words.end(),[&](size_t i){
            const auto parts=splitWhitespace(words[i].text);
            return std::any_of(parts.begin(),parts.end(),[](const std::wstring& t){const auto [g,b]=quality({Word{t,{},0}},true);return g>=3&&b==0;});
        });
        const bool broken=std::any_of(l.words.begin(),l.words.end(),[&](size_t i){return quality({words[i]},true).second>0;});
        return ((odd||(broken&&l.tokens>=2))&&!words1)||!looksLikeWords(l.text);
    });
    if(lines.empty())return {};
    std::stable_sort(lines.begin(),lines.end(),[](const LineBox& a,const LineBox& b){return a.y0<b.y0;});
    // union-find over lines stacked closely, alike in height and overlapping horizontally
    std::vector<size_t> parent(lines.size());
    std::iota(parent.begin(),parent.end(),size_t(0));
    auto root=[&](size_t i){while(parent[i]!=i){parent[i]=parent[parent[i]];i=parent[i];}return i;};
    auto across=[](const LineBox& a,const LineBox& b){return std::min(a.x1,b.x1)-std::max(a.x0,b.x0);};
    for(size_t i=0;i<lines.size();++i)for(size_t j=i+1;j<lines.size();++j){
        const auto& a=lines[i];const auto& b=lines[j];
        if(b.bullet)continue; // a new entry of a list
        const double smaller=std::min(a.h,b.h),larger=std::max(a.h,b.h);
        if(larger>smaller*1.8)continue;
        auto capitals=[](const std::wstring& t){return std::none_of(t.begin(),t.end(),isLower);};
        if(larger>1.25*smaller&&capitals(a.text)&&capitals(b.text))continue; // capitals are all one height: another size of text, or a line cut off by an edge
        const double gapY=b.y0-a.y1;
        if(gapY>3.0*smaller||gapY<-0.8*smaller)continue;
        if(across(a,b)<0.25*std::min(a.x1-a.x0,b.x1-b.x0))continue;
        // only the next line down: another one between the two is what this one goes on with
        bool between=false;
        for(size_t k=i+1;k<j&&!between;++k)between=lines[k].y0>=a.y1-0.5*smaller&&lines[k].y1<=b.y0+0.5*smaller&&across(lines[k],a)>0&&across(lines[k],b)>0;
        if(between)continue;
        // A sentence that goes on in the next line: the first line does not end one, and the next starts with a small letter, or its
        // first word had no room on the first line (that is why the line was broken).
        const auto& first=words[b.words.front()].rect;
        const bool noRoom=(a.x1-a.x0)+0.5*smaller+first.w>0.97*std::max(a.x1-a.x0,b.x1-b.x0);
        const bool open=!endsSentence(a.text);
        const bool goesOn=open&&((a.tokens>=2&&startsLower(b.text))||(a.tokens>=4&&noRoom&&gapY<=2.4*smaller));
        // Lines set further apart than usual (many games) need that evidence. Lines set closely are a paragraph when they are sentences;
        // a list (a menu's labels, a stats table) is short entries one under the other.
        const size_t fewer=std::min(a.tokens,b.tokens),more=std::max(a.tokens,b.tokens);
        const bool sentences=((fewer>=2&&more>=3)||more>=6)&&(open||!capitals(a.text)||!capitals(b.text)); // ("REMAIN CALM!" is an entry, not a line of a text in capitals)
        // A title or a menu entry broken over two lines ("LEARNING AT / HOME"): the two are clearly nearer to each other than to the entries
        // above and below them. Entries set evenly are entries.
        auto title=[&]{
            if(!open||a.tokens>3||b.tokens>3||larger>1.25*smaller||gapY>1.05*smaller||gapY<0)return false;
            auto lettersIn=[](const std::wstring& t){return std::count_if(t.begin(),t.end(),isLetter);};
            auto caps=[](const std::wstring& t){return std::none_of(t.begin(),t.end(),isLower);};
            if(lettersIn(a.text)<2||lettersIn(b.text)<2||caps(a.text)!=caps(b.text))return false;
            if(std::abs(a.x0-b.x0)>0.6*smaller&&std::abs((a.x0+a.x1)-(b.x0+b.x1))>1.2*smaller)return false;
            double outside=1e18;
            for(size_t k=0;k<lines.size();++k){
                if(k==i||k==j)continue;
                if(across(lines[k],a)>0&&lines[k].y1<=a.y0+0.3*smaller)outside=std::min(outside,a.y0-lines[k].y1);
                if(across(lines[k],b)>0&&lines[k].y0>=b.y1-0.3*smaller)outside=std::min(outside,lines[k].y0-b.y1);
            }
            return outside<4.0*smaller&&gapY<=0.7*outside;
        };
        if(!goesOn&&!(sentences&&gapY<=1.3*smaller)&&!title())continue;
        parent[root(j)]=root(i);
    }
    std::map<size_t,std::vector<size_t>> groups;
    for(size_t i=0;i<lines.size();++i)groups[root(i)].push_back(i);
    // A page of text is cut into pieces a translator takes in one go, after the end of a sentence where there is one.
    constexpr size_t kEnough=300,kMost=480; // (MyMemory takes 500 bytes)
    std::vector<std::vector<size_t>> paragraphs;
    for(const auto& [id,members]:groups){
        (void)id;
        std::vector<size_t> part;size_t length=0;
        for(size_t li:members){
            if(!part.empty()&&length+lines[li].text.size()>kMost){paragraphs.push_back(std::move(part));part.clear();length=0;}
            part.push_back(li);length+=lines[li].text.size()+1;
            if(length>=kEnough&&endsSentence(lines[li].text)){paragraphs.push_back(std::move(part));part.clear();length=0;}
        }
        if(!part.empty())paragraphs.push_back(std::move(part));
    }
    std::vector<Block> out;
    for(const auto& members:paragraphs){
        std::vector<Word> ordered; // top to bottom, left to right
        double x0=1e18,y0=1e18,x1=-1e18,y1=-1e18;
        for(size_t li:members){
            for(size_t wi:lines[li].words){
                ordered.push_back(words[wi]);
            }
            x0=std::min(x0,lines[li].x0);x1=std::max(x1,lines[li].x1);
            y0=std::min(y0,lines[li].top);y1=std::max(y1,lines[li].bottom);
        }
        if(english){
            // Small outlined text is read with stray marks ("Playöac", "F.layoac"): a model told to translate that makes
            // something up ("Hello, customer"). Words with a foreign letter in them are left out; what remains must still be a text.
            std::erase_if(ordered,[](const Word& w){
                return std::any_of(w.text.begin(),w.text.end(),[](wchar_t c){return c>=128&&isLetter(c);});
            });
            if(ordered.empty())continue;
        }
        auto text=clean(ordered,english);
        if(text.empty()||(english&&!looksLikeWords(text)))continue;
        const size_t letters=size_t(std::count_if(text.begin(),text.end(),isLetter));
        const size_t tokens=splitWhitespace(text).size();
        if(english&&tokens<2&&letters<loneLetters)continue; // a lone short word: a HUD label, not a sentence
        Block block;
        block.text=std::move(text);
        block.u0=float(clamp01((map.cropX+x0*map.scale)/map.frameW));
        block.v0=float(clamp01((map.cropY+y0*map.scale)/map.frameH));
        block.u1=float(clamp01((map.cropX+x1*map.scale)/map.frameW));
        block.v1=float(clamp01((map.cropY+y1*map.scale)/map.frameH));
        if(!(block.u1>block.u0)||!(block.v1>block.v0))continue;
        block.lines=uint32_t(members.size());
        block.words=uint32_t(ordered.size());
        {
            std::vector<uint32_t> hs;
            for(const auto& w:ordered)if(!joinMark(w.text))hs.push_back(w.rect.h);
            if(hs.empty())continue;
            block.lineH=float(clamp01(double(median(hs))*map.scale/map.frameH));
        }
        out.push_back(std::move(block));
    }
    std::stable_sort(out.begin(),out.end(),[](const Block& a,const Block& b){return blockPriority(a)>blockPriority(b);});
    if(out.size()>maxBlocks)out.resize(maxBlocks);
    return out;
}

std::wstring captionText(const std::vector<Word>& words,const FrameMap& map,bool english,bool centredOnly,size_t requestBytes){
    const size_t kMost=!english&&hasCjk(words)?requestBytes:480; // what one caption's request takes
    auto blocks=groupBlocks(words,map,english,256,4,requestBytes);
    if(centredOnly){
        auto centred=groupBlocks(centeredWords(words,map.cropX/map.scale,map.frameW/map.scale),map,english,256,4,requestBytes);
        // a dialogue box whose lines start at the left is not centred; its text still goes across the middle of the picture
        if(centred.empty())for(const auto& b:blocks)if(wordCount(b.text)>=6&&b.u0<0.5f&&b.u1>0.5f)centred.push_back(b);
        blocks=std::move(centred);
    }
    // With sentences on screen those are the caption; a button's label or a name beside them is not part of it.
    auto sentence=[&](const Block& b){const size_t n=wordCount(b.text);
        const bool capitals=std::none_of(b.text.begin(),b.text.end(),isLower)&&!hasCjk(b.text); // ("REMAIN CALM!": a menu's entry when there are real sentences)
        return (!english&&!hasCjk(b.text))||n>=5||(n>=2&&!capitals&&endsSentence(b.text));};
    if(std::any_of(blocks.begin(),blocks.end(),sentence))std::erase_if(blocks,[&](const Block& b){return !sentence(b);});
    // the most important ones that fit (they come in that order), then in the order they are read
    std::vector<Block> taken;size_t length=0;
    for(auto& b:blocks){
        if(!taken.empty()&&length+1+requestSize(b.text)>kMost)continue;
        length+=1+requestSize(b.text);
        taken.push_back(std::move(b));
    }
    std::stable_sort(taken.begin(),taken.end(),[](const Block& a,const Block& b){
        return a.v0!=b.v0?a.v0<b.v0:a.u0<b.u0;
    });
    std::wstring out;
    for(const auto& b:taken){if(!out.empty())out+=L' ';out+=b.text;}
    return out;
}

int colorBrightness(uint32_t rgb){
    return int((((rgb>>16)&0xFFu)*2126u+((rgb>>8)&0xFFu)*7152u+(rgb&0xFFu)*722u)/10000u);
}
int colorDistance(uint32_t a,uint32_t b){
    int d=0;
    for(int s:{0,8,16})d=std::max(d,std::abs(int((a>>s)&0xFFu)-int((b>>s)&0xFFu)));
    return d;
}

bool estimateTextColor(const Crop& crop,int x0,int y0,int x1,int y1,uint32_t& rgb,bool* lighter){
    x0=std::max(x0,0);y0=std::max(y0,0);x1=std::min(x1,int(crop.w));y1=std::min(y1,int(crop.h));
    if(x1-x0<6||y1-y0<4||crop.rgba.size()<size_t(crop.w)*crop.h*4)return false;
    // at most ~6000 pixels, in a regular grid
    const int step=std::max(1,int(std::sqrt(double(x1-x0)*double(y1-y0)/6000.0)));
    struct P{uint8_t r,g,b,l;};
    std::vector<P> px;
    int hist[256]={};
    for(int y=y0;y<y1;y+=step)for(int x=x0;x<x1;x+=step){
        const uint8_t* p=&crop.rgba[(size_t(y)*crop.w+size_t(x))*4];
        const uint8_t l=uint8_t((p[0]*2126u+p[1]*7152u+p[2]*722u)/10000u);
        px.push_back({p[0],p[1],p[2],l});++hist[l];
    }
    const int total=int(px.size());
    if(total<30)return false;
    // Otsu
    double sumAll=0;for(int i=0;i<256;++i)sumAll+=double(i)*hist[i];
    double wB=0,sumB=0,best=-1;int thr=128;
    for(int t=0;t<256;++t){
        wB+=hist[t];if(wB<=0)continue;
        const double wF=total-wB;if(wF<=0)break;
        sumB+=double(t)*hist[t];
        const double mB=sumB/wB,mF=(sumAll-sumB)/wF;
        const double between=wB*wF*(mB-mF)*(mB-mF);
        if(between>best){best=between;thr=t;}
    }
    double lowSum=0,highSum=0;int lowN=0,highN=0;
    for(const auto& p:px){if(p.l<=thr){lowSum+=p.l;++lowN;}else{highSum+=p.l;++highN;}}
    if(lowN<total/12||highN<total/12)return false; // one group is only noise
    const double lowMean=lowSum/lowN,highMean=highSum/highN;
    if(highMean-lowMean<50)return false;            // no contrast: nothing to tell the letters from
    const bool lettersBright=highN<=lowN;           // the smaller group is the letters
    if(lighter)*lighter=lettersBright;
    // the purest pixels of the letters' group: beyond the middle of the group, away from the threshold
    const double mid=lettersBright?highMean:lowMean;
    unsigned r=0,g=0,b=0,n=0;
    for(const auto& p:px){
        if(lettersBright?(p.l>=mid):(p.l<=mid)){r+=p.r;g+=p.g;b+=p.b;++n;}
    }
    if(!n)return false;
    rgb=((r/n)<<16)|((g/n)<<8)|(b/n);
    return true;
}

static int lightAt(const Crop& crop,int x,int y){
    const uint8_t* p=&crop.rgba[(size_t(y)*crop.w+size_t(x))*4];
    return int((p[0]*2126u+p[1]*7152u+p[2]*722u)/10000u);
}

bool Glyphs::learn(const Crop& crop,int left,int top,int right,int bottom){
    *this={};
    left=std::max(left,0);top=std::max(top,0);right=std::min(right,int(crop.w));bottom=std::min(bottom,int(crop.h));
    uint32_t rgb=0;bool light=true;
    if(right-left<8||bottom-top<6||crop.rgba.size()<size_t(crop.w)*crop.h*4||!estimateTextColor(crop,left,top,right,bottom,rgb,&light))return false;
    std::vector<int> all;
    for(int y=top;y<bottom;y+=2)for(int x=left;x<right;x+=2)all.push_back(lightAt(crop,x,y));
    std::nth_element(all.begin(),all.begin()+std::ptrdiff_t(all.size()/2),all.end());
    const int back=all[all.size()/2],letters=colorBrightness(rgb); // most of a text's box is background
    if(std::abs(letters-back)<50)return false;
    x=left;y=top;w=right-left;h=bottom-top;lighter=letters>back;
    // (nearer to the letters than halfway: scenery is seldom as bright as they are)
    level=back+(letters-back)*6/10;
    ink.assign(size_t(w)*size_t(h),0);
    for(int j=0;j<h;++j)for(int i=0;i<w;++i)ink[size_t(j)*size_t(w)+size_t(i)]=inked(crop,x+i,y+j);
    learned=size_t(std::count(ink.begin(),ink.end(),uint8_t(1)));
    return true;
}

bool Glyphs::inked(const Crop& crop,int px,int py)const{const int l=lightAt(crop,px,py);return lighter?l>=level:l<=level;}

bool Glyphs::present(const Crop& crop,int left,int top,bool refine){
    if(ink.empty())return false;
    if(left<0||top<0||left+w>int(crop.w)||top+h>int(crop.h)||crop.rgba.size()<size_t(crop.w)*crop.h*4)return false;
    std::vector<uint8_t> now(ink.size());
    size_t letters=0,kept=0,beside=0,besideInked=0;
    for(int j=0;j<h;++j)for(int i=0;i<w;++i)now[size_t(j)*size_t(w)+size_t(i)]=inked(crop,left+i,top+j);
    constexpr int reach=3; // the picture right beside a stroke, past its blurred edge
    for(int j=0;j<h;++j)for(int i=0;i<w;++i){
        const size_t at=size_t(j)*size_t(w)+size_t(i);
        if(ink[at]){++letters;kept+=now[at];continue;}
        const auto letter=[&](int a,int b){return a>=0&&b>=0&&a<w&&b<h&&ink[size_t(b)*size_t(w)+size_t(a)];};
        if(!letter(i-reach,j)&&!letter(i+reach,j)&&!letter(i,j-reach)&&!letter(i,j+reach))continue;
        if(letter(i-1,j)||letter(i+1,j)||letter(i,j-1)||letter(i,j+1))continue;
        ++beside;besideInked+=now[at];
    }
    if(letters<40||beside<40||letters*2<learned)return false; // (too little left of them to tell)
    const double held=double(kept)/double(letters),round=double(besideInked)/double(beside);
    if(held<0.8||round>0.5)return false;
    if(refine)++seen;
    // what is not lit any more was scenery, not a letter
    if(refine)for(size_t k=0;k<ink.size();++k)ink[k]=uint8_t(ink[k]&now[k]);
    return true;
}

bool Glyphs::changed(const Crop& crop,int left,int top,int cell)const{
    if(ink.empty()||!seen||crop.rgba.size()<size_t(crop.w)*crop.h*4)return false;
    cell=std::clamp(cell,8,std::max(8,h));
    const int across=std::max(1,w/cell),down=std::max(1,h/cell);
    double best=-1;bool any=false;
    std::vector<int> all(size_t(across)*size_t(down)),kept(all.size());
    for(const int dy:{0,-1,1,-2,2})for(const int dx:{0,-1,1,-2,2}){
        const int x0=left+dx,y0=top+dy;
        if(x0<0||y0<0||x0+w>int(crop.w)||y0+h>int(crop.h))continue;
        std::fill(all.begin(),all.end(),0);std::fill(kept.begin(),kept.end(),0);
        int total=0,held=0;
        for(int j=0;j<h;++j)for(int i=0;i<w;++i){
            if(!ink[size_t(j)*size_t(w)+size_t(i)])continue;
            const size_t at=size_t(std::min(down-1,j*down/h))*size_t(across)+size_t(std::min(across-1,i*across/w));
            const bool now=inked(crop,x0+i,y0+j);
            ++all[at];kept[at]+=now;++total;held+=now;
        }
        if(total<40)return false;
        const double share=double(held)/double(total);
        if(share<=best)continue;
        best=share;any=false;
        // a part of a letter's size that has a stroke's worth of ink, and lost about half of it
        for(size_t k=0;k<all.size();++k)any=any||(all[k]*16>=cell*cell&&kept[k]*20<all[k]*11);
        if(!any)return false;
    }
    return any;
}

// How much of `part` is a piece of `whole`: the share of its words that stand in the whole in the same order and side by side (one word lost or
// torn in two is allowed for). Counting words wherever they are took "Thank you fur your patronage!" for a piece of "We're happy to look after
// your Monsties fur you!", and the old translation stayed over the new sentence. Short words must be the same ("you" is not "your").
static double pieceShare(const std::vector<std::wstring>& part,const std::vector<std::wstring>& whole,double alike,bool fromStart){
    if(part.empty()||whole.empty())return 0;
    if(std::any_of(part.begin(),part.end(),[](const std::wstring& t){return isCjk(t[0]);})){
        // characters: whole words are not made and compared for each pair (a paragraph has a hundred and more of them)
        std::map<std::wstring,int> ids;
        auto numbers=[&](const std::vector<std::wstring>& v){std::vector<int> out;for(const auto& t:v)out.push_back(ids.try_emplace(lowered(t),int(ids.size())).first->second);return out;};
        const auto a=numbers(part),b=numbers(whole);
        const size_t allowed=a.size()+std::max<size_t>(1,a.size()/8);
        size_t most=0;
        std::vector<size_t> prev,cur;
        for(size_t from=0;from<b.size();++from){
            if(fromStart&&from>2)break;
            if(from&&a[0]!=b[from]&&(a.size()<2||a[1]!=b[from]))continue; // (it starts with one of its first two characters)
            const size_t n=std::min(b.size()-from,allowed);
            prev.assign(n+1,0);cur.assign(n+1,0);
            for(int x:a){
                for(size_t k=0;k<n;++k)cur[k+1]=x==b[from+k]?prev[k]+1:std::max(prev[k+1],cur[k]);
                std::swap(prev,cur);
            }
            most=std::max(most,prev[n]);
        }
        return double(most)/double(a.size());
    }
    auto same=[&](const std::wstring& a0,const std::wstring& b0){
        const auto a=lowered(core(a0)),b=lowered(core(b0));
        if(a.empty()||b.empty())return a0==b0;
        return a==b||(std::min(a.size(),b.size())>=5&&similarAtLeast(a,b,alike));
    };
    size_t best=0;
    const size_t span=part.size()+1;
    for(size_t from=0;from<whole.size();++from){
        if(fromStart&&from>1)break;
        const size_t to=std::min(whole.size(),from+span);
        std::vector<size_t> prev(to-from+1,0),cur(to-from+1,0); // longest common run in order
        for(const auto& a:part){
            for(size_t k=from;k<to;++k)cur[k-from+1]=same(a,whole[k])?prev[k-from]+1:std::max(prev[k-from+1],cur[k-from]);
            std::swap(prev,cur);
        }
        best=std::max(best,prev[to-from]);
    }
    return double(best)/double(part.size());
}

bool partialOf(const std::wstring& part,const std::wstring& whole){
    if(part.size()<3||part.size()*5>=whole.size()*4)return false;
    return pieceShare(tokensOf(part),tokensOf(whole),0.7,false)>=0.7;
}

bool fragmentOf(const Block& part,const std::wstring& wholeText,float u0,float v0,float u1,float v1){
    // a piece that starts where the text starts, on a text of one line, has the text's first words
    const bool oneLine=(part.v1-part.v0)>=0.6f*(v1-v0);
    const bool fromStart=oneLine&&std::fabs(part.u0-u0)<0.25f*std::max(0.0f,part.u1-part.u0)&&part.u1>part.u0;
    if(part.text.size()*5>=wholeText.size()*4)return false; // a read of the whole text is the block's, whatever its box (the box jitters)
    const auto pw=tokensOf(part.text),ww=tokensOf(wholeText);
    if(part.text.size()>=3&&pieceShare(pw,ww,0.7,fromStart)>=0.7)return true;
    const double areaPart=double(std::max(0.0f,part.u1-part.u0))*std::max(0.0f,part.v1-part.v0);
    const double areaWhole=double(std::max(0.0f,u1-u0))*std::max(0.0f,v1-v0);
    if(areaPart<=0||areaWhole<=0||areaPart>0.8*areaWhole)return false;
    const double ix=std::min(part.u1,u1)-std::max(part.u0,u0),iy=std::min(part.v1,v1)-std::max(part.v0,v0);
    if(ix<=0||iy<=0||ix*iy<0.8*areaPart)return false;
    // inside the box: a fragment when about half or more of its words are the whole's, in its order (a misread piece keeps some of them)
    return pieceShare(pw,ww,0.6,fromStart)>=0.5;
}

// 1: the same text, 0: nothing alike (edit distance, case-insensitive).
static double likeness(const std::wstring& a0,const std::wstring& b0){
    if(a0.empty()||b0.empty())return 0;
    const auto a=lowered(a0),b=lowered(b0);
    std::vector<size_t> prev(b.size()+1),cur(b.size()+1);
    std::iota(prev.begin(),prev.end(),size_t(0));
    for(size_t i=1;i<=a.size();++i){
        cur[0]=i;
        for(size_t j=1;j<=b.size();++j)cur[j]=std::min({prev[j]+1,cur[j-1]+1,prev[j-1]+(a[i-1]!=b[j-1]?1:0)});
        std::swap(prev,cur);
    }
    return 1.0-double(prev[b.size()])/double(std::max(a.size(),b.size()));
}
// `part` stands somewhere in `whole`, allowing for OCR differences ("Cpnversatiori Log" in "W.SHid%V .qpnversatiomliog").
static bool standsIn(const std::wstring& part,const std::wstring& whole){
    if(part.empty()||whole.empty())return false;
    const auto a=lowered(part),b=lowered(whole);
    std::vector<size_t> prev(b.size()+1,0),cur(b.size()+1); // (it may start and end anywhere in the whole)
    for(size_t i=1;i<=a.size();++i){
        cur[0]=i;
        for(size_t j=1;j<=b.size();++j)cur[j]=std::min({prev[j]+1,cur[j-1]+1,prev[j-1]+(a[i-1]!=b[j-1]?1:0)});
        std::swap(prev,cur);
    }
    return double(*std::min_element(prev.begin(),prev.end()))<=0.4*double(a.size());
}

// How far an edge of a box may be off before it counts as another box.
static float edgeTolV(float lineH){return std::max(0.006f,0.8f*lineH);}
static float edgeTolU(float lineH){return std::max(0.008f,0.5625f*lineH);} // across: about one line height (the frame is wider than it is tall)

bool sameExtent(const Block& read,const TrackedBlock& b){
    const float lineH=b.lineH>0?b.lineH:read.lineH;
    return std::fabs((read.u1-read.u0)-(b.u1-b.u0))<=1.5f*edgeTolU(lineH)&&std::fabs((read.v1-read.v0)-(b.v1-b.v0))<=1.5f*edgeTolV(lineH);
}

// The box of a block is the one most of its latest reads have, not the one the latest read has. Over scenery that shows through, every other
// read has a leaf or a button's icon for a letter at one end of the line, or runs into the text beside it; taking those boxes made the
// translation jump and change its size from read to read.
void BlockTracker::takeExtent(Entry& e,const Block& b){
    constexpr size_t kReads=7;
    auto& kb=e.block;
    const float tolU=edgeTolU(b.lineH),tolV=edgeTolV(b.lineH);
    auto take=[&]{kb.u0=b.u0;kb.v0=b.v0;kb.u1=b.u1;kb.v1=b.v1;kb.resized=true;};
    auto fitsBox=[&](const Entry::Extent& x,float u0,float v0,float u1,float v1,float f){
        return std::fabs(x.u0-u0)<=tolU*f&&std::fabs(x.u1-u1)<=tolU*f&&std::fabs(x.v0-v0)<=tolV*f&&std::fabs(x.v1-v1)<=tolV*f;
    };
    const Entry::Extent read{b.u0,b.v0,b.u1,b.v1};
    // Moved (a page that scrolls, another place): the whole box went the same way by more than the reads scatter, or is somewhere else.
    const float du=((b.u0+b.u1)-(kb.u0+kb.u1))/2,dv=((b.v0+b.v1)-(kb.v0+kb.v1))/2;
    const bool apart=b.u0>=kb.u1||b.u1<=kb.u0||b.v0>=kb.v1||b.v1<=kb.v0;
    const bool moved=(std::fabs(du)>2.5f*tolU||std::fabs(dv)>2.5f*tolV)&&fitsBox(read,kb.u0+du,kb.v0+dv,kb.u1+du,kb.v1+dv,1.0f);
    if(kb.u1<=kb.u0||apart||moved){
        take();
        kb.resized=false; // (it only went somewhere else: whoever follows it goes on from there)
        e.extents.assign(1,read);
        return;
    }
    e.extents.push_back(read);
    if(e.extents.size()>kReads)e.extents.erase(e.extents.begin());
    if(fitsBox(read,kb.u0,kb.v0,kb.u1,kb.v1,1.0f))return;
    size_t with=0,kept=0;
    for(const auto& x:e.extents){
        if(fitsBox(x,b.u0,b.v0,b.u1,b.v1,1.0f))++with;
        else if(fitsBox(x,kb.u0,kb.v0,kb.u1,kb.v1,1.0f))++kept;
    }
    // (as many for it as for the old one is enough when the last two reads agree on it)
    const bool twice=e.extents.size()>=2&&fitsBox(e.extents[e.extents.size()-2],b.u0,b.v0,b.u1,b.v1,1.0f);
    if(twice&&(with>kept||(with==kept&&e.extents.size()<5)))take();
}

int BlockTracker::strangeIn(const std::wstring& text)const{
    if(!isWord)return 0;
    int n=0;
    for(const auto& t:splitWhitespace(text)){
        const auto word=trimMatches(t,[](wchar_t c){return !isAlnum(c);});
        if(word.size()>=2&&std::all_of(word.begin(),word.end(),[](wchar_t c){return isLetter(c)||c==L'\'';})&&isWord(word))continue;
        n+=int(word.size());
    }
    return n;
}

// The OCR reads small text over scenery a little differently every time ("Cpnversatiori Log", "Conyersation Log", "Conversation Log"). The
// text that settled first need not be a good read: the way it is read most often takes its place, once, when it is clearly ahead.
bool BlockTracker::takeReading(Entry& e,const std::wstring& text)const{
    auto find=[&](const std::wstring& t){return std::find_if(e.tally.begin(),e.tally.end(),[&](const auto& x){return x.first==t;});};
    auto at=find(text);
    if(at==e.tally.end()){
        // full: the least read one makes room, of those the one furthest from being words
        if(e.tally.size()>=24)e.tally.erase(std::min_element(e.tally.begin(),e.tally.end(),[&](const auto& a,const auto& b){
            return a.second!=b.second?a.second<b.second:strangeIn(a.first)>strangeIn(b.first);}));
        e.tally.push_back({text,0});
        at=e.tally.end()-1;
    }
    ++at->second;
    const int lead=3<<std::min(e.corrected,4); // every correction needs more evidence than the last: two readings about as frequent must not take turns
    // word by word among the reads that have as many words: a read with one letter off still counts for its other words
    const auto have=tokensOf(e.block.text);
    if(e.settled&&!have.empty()&&similarAtLeast(text,e.block.text,0.6)){
        std::vector<std::vector<std::pair<std::wstring,int>>> said(have.size());
        for(const auto& [t,n]:e.tally){
            const auto words=tokensOf(t);
            if(words.size()!=have.size())continue;
            for(size_t k=0;k<words.size();++k){
                auto w=std::find_if(said[k].begin(),said[k].end(),[&](const auto& x){return x.first==words[k];});
                if(w==said[k].end())said[k].push_back({words[k],n});else w->second+=n;
            }
        }
        auto better=have;bool other=false;
        for(size_t k=0;k<have.size();++k){
            int own=0;
            for(const auto& [t,n]:said[k])if(t==have[k])own=n;
            for(const auto& [t,n]:said[k]){
                if(lowered(core(t))==lowered(core(have[k])))continue;
                if(voicedOf(have[k],t))continue; // (a lost voicing mark is no other reading)
                if(voicedOf(t,have[k])){if(n>=2){better[k]=t;own=n;other=true;}continue;}
                const int is=strangeIn(t),was=strangeIn(better[k]);
                // (fewer strange letters only because some were not read: "Farore" is no better than "Farore's")
                if(is&&core(t).size()<core(have[k]).size()&&lowered(core(have[k])).find(lowered(core(t)))!=std::wstring::npos)continue;
                // (a name is no word either: it comes back when it is read far more often than the word that was taken for it)
                if(is<was?n<2||n*3<own:is>was?n<4*own+lead:n<3||n<own+lead||n*2<own*3)continue;
                if(is==was&&quality({Word{t,{},0}},true).second>quality({Word{have[k],{},0}},true).second)continue;
                better[k]=t;own=n;other=true;
            }
        }
        if(other){e.block.text=e.candidate=joinTokens(better);++e.corrected;return true;}
    }
    if(!e.settled||text==e.block.text||!similarAtLeast(text,e.block.text,0.6))return false;
    const auto own=find(e.block.text);
    const int before=own==e.tally.end()?0:own->second;
    // the same text with a word more at its end, read so twice: the end of a line that was typed out, or that was not read at first
    if(at->second>=2&&at->second>=before&&text.size()>e.block.text.size()+2&&text.compare(0,e.block.text.size(),e.block.text)==0&&
       quality({Word{tokensOf(text).back(),{},0}},true).second==0&&endsSentence(text)){
        e.block.text=e.candidate=text;
        return true;
    }
    const size_t count=tokensOf(text).size();
    if(count==have.size())return false; // (looked at word by word above)
    // Read with another number of words ("Conversa ion Log" / "Conversation Log"): what those reads say together, word by word, against what
    // the reads with as many words as the text has now say.
    std::vector<std::vector<std::pair<std::wstring,int>>> said(count);
    int reads=0,ownReads=0;
    for(const auto& [t,n]:e.tally){
        const auto words=tokensOf(t);
        if(words.size()==have.size())ownReads+=n;
        if(words.size()!=count||!similarAtLeast(t,text,0.6))continue;
        reads+=n;
        for(size_t k=0;k<count;++k){
            auto w=std::find_if(said[k].begin(),said[k].end(),[&](const auto& x){return x.first==words[k];});
            if(w==said[k].end())said[k].push_back({words[k],n});else w->second+=n;
        }
    }
    std::vector<std::wstring> together;
    for(auto& words:said){
        const auto best=std::max_element(words.begin(),words.end(),[&](const auto& x,const auto& y){
            const int sx=x.second>=2?strangeIn(x.first):INT_MAX,sy=y.second>=2?strangeIn(y.first):INT_MAX; // (once is no evidence)
            return sx!=sy?sx>sy:x.second<y.second;});
        if(best==words.end()||best->second<2)return false;
        together.push_back(best->first);
    }
    const auto better=joinTokens(together);
    if(lowered(core(better))==lowered(core(e.block.text))&&strangeIn(better)>=strangeIn(e.block.text))return false; // (only a comma more: not worth a new translation)
    const int is=strangeIn(better),was=strangeIn(e.block.text);
    if(is&&is<was&&count>have.size()&&reads<ownReads+lead)return false; // (more pieces, still no words: a word torn in two)
    if(is>was||(is<was&&core(better).size()+2>=core(e.block.text).size()?reads*3<ownReads:reads<3||reads<ownReads+lead||reads*2<ownReads*3))return false;
    // the oftener read one, unless it is the one with odd letters in it
    if(quality({Word{better,{},0}},true).second>quality({Word{e.block.text,{},0}},true).second||textScore(better)+4<textScore(e.block.text))return false;
    e.block.text=e.candidate=better;++e.corrected;
    return true;
}

// Words of a text that the one before it had nothing like: real words, not the letters of its own misread.
int BlockTracker::novelWords(const std::wstring& text,const std::wstring& before)const{
    if(hasCjk(text)){
        // Without spaces: a run of characters that never stand side by side in the other text (a misread character makes a run of two only).
        std::vector<std::wstring> now=tokensOf(text),old=tokensOf(before);
        auto pairIn=[&](size_t i){for(size_t k=0;k+1<old.size();++k)if(old[k]==now[i]&&old[k+1]==now[i+1])return true;return false;};
        int n=0,run=0;
        for(size_t i=0;i+1<now.size();++i){
            run=pairIn(i)?0:run+1;
            if(run==3||run==5)++n;
        }
        return n;
    }
    const auto had=splitWhitespace(before);
    int n=0;
    for(const auto& w:splitWhitespace(text)){
        const auto word=core(w);
        if(word.size()<3||(isWord&&strangeIn(w)>0))continue;
        if(std::none_of(had.begin(),had.end(),[&](const std::wstring& x){return lowered(core(x))==lowered(word)||likeness(core(x),word)>=0.5;}))++n;
    }
    return n;
}

bool BlockTracker::feed(const std::vector<Block>& blocks,bool sure,int64_t now,const StillThere& stillThere,const StillThere& lettersThere,const StillThere& lettersChanged){
    bool changed=false;
    for(auto& e:entries_)e.block.resized=e.block.readNow=false;
    struct Pair{float score;size_t block,entry;};
    std::vector<Pair> pairs;
    for(size_t b=0;b<blocks.size();++b)for(size_t e=0;e<entries_.size();++e){
        const auto& entry=entries_[e];
        Block box;
        box.u0=entry.block.u0;box.v0=entry.block.v0;box.u1=entry.block.u1;box.v1=entry.block.v1;
        const float iou=blockIou(blocks[b],box);
        const bool alike=similarAtLeast(blocks[b].text,entry.candidate,0.6)||similarAtLeast(blocks[b].text,entry.block.text,0.6);
        // (a label read with a leaf or an icon beside it as letters: "Sy .,Hide,")
        const float ix=std::min(blocks[b].u1,box.u1)-std::max(blocks[b].u0,box.u0),iy=std::min(blocks[b].v1,box.v1)-std::max(blocks[b].v0,box.v0);
        const bool around=entry.settled&&ix>0&&iy>0&&ix*iy>=0.8f*(box.u1-box.u0)*(box.v1-box.v0)&&standsIn(entry.block.text,blocks[b].text);
        if(iou>=0.3f||alike||around)pairs.push_back({iou+(alike?1.0f:0.0f),b,e});
    }
    std::stable_sort(pairs.begin(),pairs.end(),[](const Pair& a,const Pair& b){return a.score>b.score;});
    std::vector<bool> blockTaken(blocks.size(),false),entryTaken(entries_.size(),false);
    // Two texts side by side that this read ran together ("Hide (L) Conversation Log": the button's icon between them was read as letters):
    // both are still there, and the read says nothing about the box or the words of either. (When it goes on it is believed.)
    for(size_t b=0;b<blocks.size();++b){
        std::vector<size_t> under;
        for(size_t e=0;e<entries_.size();++e){
            const auto& k=entries_[e].block;
            if(!entries_[e].settled||entryTaken[e]||k.replaced||k.missedReads>2)continue;
            const float ix=std::min(blocks[b].u1,k.u1)-std::max(blocks[b].u0,k.u0),iy=std::min(blocks[b].v1,k.v1)-std::max(blocks[b].v0,k.v0);
            if(ix>0&&iy>0&&ix*iy>=0.6f*(k.u1-k.u0)*(k.v1-k.v0))under.push_back(e);
        }
        if(under.size()<2)continue;
        bool beside=true,known=false,held=false;
        for(size_t i=0;i<under.size();++i){
            const auto& x=entries_[under[i]].block;
            known=known||standsIn(x.text,blocks[b].text);
            held=held||entries_[under[i]].glued>=4;
            for(size_t j=i+1;j<under.size();++j){
                const auto& y=entries_[under[j]].block;
                if(std::min(x.v1,y.v1)-std::max(x.v0,y.v0)<0.5f*std::min(x.v1-x.v0,y.v1-y.v0)||std::min(x.u1,y.u1)>std::max(x.u0,y.u0))beside=false;
            }
        }
        if(!beside||!known||held)continue;
        blockTaken[b]=true;
        for(size_t e:under){
            entryTaken[e]=true;
            ++entries_[e].glued;entries_[e].other=0;
            entries_[e].block.missedReads=0;entries_[e].block.lastSeenMs=now;
        }
    }
    for(size_t e=0;e<entries_.size();++e)if(!entryTaken[e]&&std::any_of(blocks.begin(),blocks.end(),[&](const Block& b){return sameExtent(b,entries_[e].block);}))entries_[e].glued=0;
    for(const auto& p:pairs){
        if(blockTaken[p.block]||entryTaken[p.entry])continue;
        blockTaken[p.block]=entryTaken[p.entry]=true;
        const auto& b=blocks[p.block];
        auto& e=entries_[p.entry];
        // Another text with much the same words (the description of the next item in a list: "Din's power has been infused into this magic..." /
        // "Nayru's power has been infused into this magic..."). By its letters alone it passes for a misread of the text that was here. What
        // tells it apart: letters of the old text have left the picture, or there are real words in it the old one had nothing like.
        if(e.settled&&lowered(core(b.text))!=lowered(core(e.block.text))&&
           (similarAtLeast(b.text,e.block.text,0.6)||partialOf(b.text,e.block.text)||partialOf(e.block.text,b.text))){
            const bool left=lettersChanged&&lettersChanged(e.block);
            if(left||novelWords(b.text,e.block.text)>=2){
                const bool same=b.text==e.fresh;
                e.freshReads=similarAtLeast(b.text,e.fresh,0.9)?e.freshReads+1:1;
                e.fresh=b.text;++e.suspected;
                e.block.missedReads=0;e.block.lastSeenMs=now;
                if(!(same||(left&&(e.freshReads>=2||e.suspected>=3)))){
                    // (a read of a part of it may be the old text with something in front of it: that one stays until it is sure)
                    if(left&&!e.block.replaced&&!fragmentOf(b,e.block.text,e.block.u0,e.block.v0,e.block.u1,e.block.v1)){e.block.replaced=true;++e.block.swaps;}
                    continue;
                }
                if(!e.block.replaced)++e.block.swaps;
                e.block.text=e.candidate=b.text;e.candidateSince=now;e.good=sure;
                e.block.u0=b.u0;e.block.v0=b.v0;e.block.u1=b.u1;e.block.v1=b.v1;
                e.block.resized=e.block.readNow=true;e.block.replaced=false;
                e.block.lines=b.lines;
                if(b.lineH>0){e.lineHs.assign(1,b.lineH);if(std::fabs(b.lineH-e.block.lineH)>0.12f*e.block.lineH)e.block.lineH=b.lineH;}
                if(b.hasColor){e.block.hasColor=true;e.block.rgb=b.rgb;}
                e.extents.assign(1,{b.u0,b.v0,b.u1,b.v1});
                e.tally.assign(1,{b.text,1});
                e.passed.clear();e.piece.clear();e.fresh.clear();
                e.alike=e.other=e.corrected=e.pieces=e.freshReads=e.suspected=0;
                changed=true;
                continue;
            }
        }
        e.fresh.clear();e.freshReads=e.suspected=0;
        // A read of only part of the line says nothing new about where the block is, how big it is or what it says: it only shows
        // that the block is still there. (Taking its box made the box shrink and jump from read to read.)
        if(e.settled&&fragmentOf(b,e.block.text,e.block.u0,e.block.v0,e.block.u1,e.block.v1)){
            e.block.missedReads=0;e.block.lastSeenMs=now;
            e.other=0;e.block.replaced=false;
            // ...unless read after read says just that: then it is the whole text, and the longer one was a read with scenery in it.
            e.pieces=similarAtLeast(b.text,e.piece,0.9)?e.pieces+1:1;
            e.piece=b.text;
            if(e.pieces<5)continue;
            e.block.text=e.candidate=b.text;e.candidateSince=now;
            e.block.u0=b.u0;e.block.v0=b.v0;e.block.u1=b.u1;e.block.v1=b.v1;e.block.resized=true;
            e.block.lines=b.lines;
            e.extents.assign(1,{b.u0,b.v0,b.u1,b.v1});
            e.tally.assign(1,{b.text,1});
            e.pieces=0;e.piece.clear();e.corrected=0;
            changed=true;
            continue;
        }
        e.pieces=0;e.piece.clear();
        const bool alikeNow=!e.settled||similarAtLeast(b.text,e.block.text,0.6)||partialOf(b.text,e.block.text)||partialOf(e.block.text,b.text)||standsIn(e.block.text,b.text);
        e.block.readNow=e.settled&&similarAtLeast(b.text,e.block.text,0.6);
        // Read as something else while the strokes of its letters are all still in the picture: a misread ("qpnyersatiomlog"), not another text.
        if(!alikeNow&&lettersThere&&lettersThere(e.block)){
            e.block.missedReads=0;e.block.lastSeenMs=now;
            e.other=0;e.block.replaced=false;
            continue;
        }
        // Another text where this one was: the next line of a dialogue. The settled text has left (at once when it was already missed, else when
        // a second read says so too): it must not count as seen again until the new one settles.
        if(!alikeNow){
            ++e.other;
            if(e.block.missedReads>0||e.other>=2||(lettersChanged&&lettersChanged(e.block)))e.block.replaced=true;
        }else{e.other=0;e.block.replaced=false;}
        e.alike=similarAtLeast(b.text,e.candidate,0.9)?e.alike+1:0;
        // (a read that lost letters at an end has a box that is too short by them: no measure of the text's)
        const bool cut=e.settled&&b.text.size()+1<e.block.text.size()&&b.u0>=e.block.u0-edgeTolU(b.lineH)&&b.u1<=e.block.u1+edgeTolU(b.lineH);
        if(!cut)takeExtent(e,b);
        // (a read that ran into something else is no measure of the letters' height and colour either)
        const bool fits=sameExtent(b,e.block);
        // the line height is the median word height of a read and moves by a pixel or two between reads: it only changes
        // with a real change (the font size follows it)
        // (the median of the latest reads: one read a pixel or two off does not change the font size)
        if(b.lineH>0&&(fits||e.block.lineH<=0)){
            e.lineHs.push_back(b.lineH);
            if(e.lineHs.size()>9)e.lineHs.erase(e.lineHs.begin());
            auto sorted=e.lineHs;
            std::sort(sorted.begin(),sorted.end());
            const float median=sorted[sorted.size()/2];
            if(e.block.lineH<=0||std::fabs(median-e.block.lineH)>0.25f*e.block.lineH)e.block.lineH=median;
            // a real change (another font size): two reads in a row that agree and are far from the current value are taken at once (while
            // the text is new; later the median decides)
            const size_t n=e.lineHs.size();
            if(n>=2&&n<=6){
                const float x=e.lineHs[n-1],y=e.lineHs[n-2];
                if(std::fabs(x-y)<=0.1f*x&&std::fabs(x-e.block.lineH)>0.25f*e.block.lineH)e.block.lineH=(x+y)/2;
            }
        }
        if(fits)e.block.lines=b.lines;
        // the colour of the letters: kept while the reads agree, changed when one is clearly another colour (a different text, a highlight)
        if(b.hasColor&&fits&&(!e.block.hasColor||colorDistance(b.rgb,e.block.rgb)>70)){e.block.hasColor=true;e.block.rgb=b.rgb;}
        e.block.missedReads=0;e.block.lastSeenMs=now;
        // The OCR reads small outlined text a little differently every time ("Switch to Auto Playback" / "Switöt AL to Playöac"):
        // reads this alike are one text, and the cleanest of them is kept until it settles.
        bool isNew=false;
        if(!similarAtLeast(b.text,e.candidate,0.65)){
            // a whole line of a dialogue that was there for one read, and already the next one: it was said all the same
            if(e.good&&!(e.settled&&similarAtLeast(e.candidate,e.block.text,0.6))&&saidLine(e.candidate,b.text)){
                e.passed.push_back({e.candidate,e.candidateSince});
                if(e.passed.size()>4)e.passed.erase(e.passed.begin());
            }
            e.candidate=b.text;e.candidateSince=now;e.good=sure;isNew=true;
            e.tally.clear();e.corrected=0;
        }
        else if(b.text.size()>e.candidate.size()+e.candidate.size()/7+1){
            // the text grew (a dialogue typed out letter by letter, a read that caught the end of the line): wait for it to settle again
            e.candidate=b.text;e.candidateSince=now;isNew=true;
        }
        else if(!e.settled&&(strangeIn(b.text)<strangeIn(e.candidate)||(strangeIn(b.text)==strangeIn(e.candidate)&&cleaner(b.text,e.candidate))))e.candidate=b.text;
        // One read with something more in it (scenery, a button's icon), and the next has the text as it was: nothing grew.
        else if(e.settled&&e.candidate.size()>e.block.text.size()&&likeness(b.text,e.block.text)>likeness(b.text,e.candidate)){e.candidate=e.block.text;e.candidateSince=now;}
        if(takeReading(e,b.text))changed=true;
        if(b.text.size()+1>=e.candidate.size())e.whole={b.u0,b.v0,b.u1,b.v1};
        // (a whole sentence read letter for letter the same twice is no noise, however unsure the reads are of the rest of the picture)
        const bool same=e.alike>=1&&b.text==e.candidate&&saidLine(b.text,{});
        const int64_t wait=sure||same||e.alike>=2?stableMs:stableMs*3;
        if(!isNew&&e.candidateSince>=0&&now-e.candidateSince>=wait&&(!e.settled||!similarAtLeast(e.candidate,e.block.text,0.6)||e.candidate.size()>e.block.text.size()+e.block.text.size()/7+1)){
            const bool first=!e.settled;
            if(e.settled&&similarAtLeast(e.candidate,e.block.text,0.6))e.passed.clear(); // (the same line grew)
            e.block.text=e.candidate;
            e.other=0;e.block.replaced=false;
            e.block.readNow=true;
            e.block.passed.clear();
            for(auto& [text,at]:e.passed)if(now-at<=3000)e.block.passed.push_back(std::move(text)); // (later than that it is history)
            e.block.passedCount+=e.block.passed.size();
            e.passed.clear();
            // the box of the new text is the box it is read with (a box taken while the text was still being typed is too short, and so is that
            // of a read that lost the beginning: "n's Fire")
            e.block.u0=e.whole.u0;e.block.v0=e.whole.v0;e.block.u1=e.whole.u1;e.block.v1=e.whole.v1;e.block.resized=true;
            e.extents.assign(1,e.whole);
            if(!first&&b.lineH>0){e.lineHs.assign(1,b.lineH);if(std::fabs(b.lineH-e.block.lineH)>0.12f*e.block.lineH)e.block.lineH=b.lineH;}
            if(first){e.settled=true;e.order=++orderCounter_;}
            changed=true;
        }
    }
    for(size_t e=0;e<entries_.size();++e){
        if(entryTaken[e])continue;
        {
            // Another text is written where this one was (a shorter sentence in the same dialogue box): it has left. The picture under it is no
            // proof of the contrary: most of it is the paper of the box, which looks the same whatever is written on it.
            const auto& kb=entries_[e].block;
            const bool other=entries_[e].settled&&std::any_of(blocks.begin(),blocks.end(),[&](const Block& b){
                const float ix=std::min(b.u1,kb.u1)-std::max(b.u0,kb.u0),iy=std::min(b.v1,kb.v1)-std::max(b.v0,kb.v0);
                return ix>0&&iy>0&&ix*iy>=0.5f*(b.u1-b.u0)*(b.v1-b.v0)&&!similarAtLeast(b.text,kb.text,0.6)&&!partialOf(kb.text,b.text)
                    &&!fragmentOf(b,kb.text,kb.u0,kb.v0,kb.u1,kb.v1);
            });
            if(other&&!(lettersThere&&lettersThere(kb))){
                ++entries_[e].other;
                if(kb.missedReads>0||entries_[e].other>=2)entries_[e].block.replaced=true;
                ++entries_[e].block.missedReads;
                continue;
            }
        }
        if(stillThere&&entries_[e].settled&&stillThere(entries_[e].block)){
            entries_[e].block.missedReads=0;entries_[e].block.lastSeenMs=now;
            continue;
        }
        auto& gone=entries_[e];
        ++gone.block.missedReads;
        // the last line of a dialogue, there for one read only: nothing comes to settle at its place, so it is reported now
        if(gone.settled&&gone.block.missedReads==2&&gone.good&&!similarAtLeast(gone.candidate,gone.block.text,0.6)&&saidLine(gone.candidate,{})){
            gone.block.passed.clear();
            for(auto& [text,at]:gone.passed)if(now-at<=3000)gone.block.passed.push_back(std::move(text));
            gone.block.passed.push_back(gone.candidate);
            gone.block.passedCount+=gone.block.passed.size();
            gone.passed.clear();gone.good=false;gone.candidate=gone.block.text;
            gone.block.replaced=true; // the settled text left before that line came
            changed=true;
        }
    }
    std::erase_if(entries_,[&](const Entry& e){
        const int64_t unseen=now-e.block.lastSeenMs;
        if(e.block.missedReads==0)return false;
        if(e.settled){if(unseen>retainMs){changed=true;return true;}return false;}
        return unseen>dropUnsettledMs;
    });
    for(size_t b=0;b<blocks.size();++b){
        if(blockTaken[b])continue;
        // the other piece of a line whose first piece was matched above: not a block of its own
        if(std::any_of(entries_.begin(),entries_.end(),[&](const Entry& e){return e.settled&&fragmentOf(blocks[b],e.block.text,e.block.u0,e.block.v0,e.block.u1,e.block.v1);}))continue;
        if(entries_.size()>=maxBlocks){
            // A scene change: blocks that left the picture give their place to the ones that came, the longest gone first.
            auto gone=entries_.end();
            for(auto it=entries_.begin();it!=entries_.end();++it)
                if(it->block.missedReads>0&&(gone==entries_.end()||it->block.lastSeenMs<gone->block.lastSeenMs))gone=it;
            if(gone==entries_.end())continue;
            if(gone->settled)changed=true;
            entries_.erase(gone);
        }
        Entry e;
        e.block.id=nextId_++;
        e.block.u0=blocks[b].u0;e.block.v0=blocks[b].v0;e.block.u1=blocks[b].u1;e.block.v1=blocks[b].v1;
        e.block.lines=blocks[b].lines;e.block.lineH=blocks[b].lineH;e.block.lastSeenMs=now;
        e.block.hasColor=blocks[b].hasColor;e.block.rgb=blocks[b].rgb;
        e.lineHs.assign(1,blocks[b].lineH);
        e.extents.assign(1,{blocks[b].u0,blocks[b].v0,blocks[b].u1,blocks[b].v1});
        e.whole=e.extents[0];
        e.tally.assign(1,{blocks[b].text,1});
        e.candidate=blocks[b].text;e.candidateSince=now;e.good=sure;
        entries_.push_back(std::move(e));
    }
    // A piece of a line that was read (and settled) before the whole line was, kept as a block of its own beside it: the whole line has
    // it inside its box and its words, so only the whole stays (two blocks on one line cover it half each and pile up their translations).
    std::vector<bool> piece(entries_.size(),false);
    for(size_t i=0;i<entries_.size();++i){
        if(!entries_[i].settled)continue;
        const auto& whole=entries_[i].block;
        for(size_t j=0;j<entries_.size();++j){
            if(i==j||piece[i]||piece[j])continue;
            const auto& part=entries_[j].block;
            const std::wstring& partText=entries_[j].settled?part.text:entries_[j].candidate;
            if(partText.size()*5>=whole.text.size()*4)continue;
            Block pb;pb.text=partText;pb.u0=part.u0;pb.v0=part.v0;pb.u1=part.u1;pb.v1=part.v1;
            if(!fragmentOf(pb,whole.text,whole.u0,whole.v0,whole.u1,whole.v1))continue;
            // really on that line: most of the piece lies inside the whole's box
            const double ix=std::min(part.u1,whole.u1)-std::max(part.u0,whole.u0),iy=std::min(part.v1,whole.v1)-std::max(part.v0,whole.v0);
            const double area=double(std::max(0.0f,part.u1-part.u0))*std::max(0.0f,part.v1-part.v0);
            if(ix<=0||iy<=0||area<=0||ix*iy<0.8*area)continue;
            piece[j]=true;
        }
    }
    {
        size_t k=0;
        for(size_t j=0;j<entries_.size();++j){
            if(piece[j]){if(entries_[j].settled)changed=true;continue;}
            if(k!=j)entries_[k]=std::move(entries_[j]);
            ++k;
        }
        entries_.resize(k);
    }
    return changed;
}

std::vector<TrackedBlock> BlockTracker::shown()const{
    std::vector<const Entry*> settled;
    for(const auto& e:entries_)if(e.settled)settled.push_back(&e);
    std::stable_sort(settled.begin(),settled.end(),[](const Entry* a,const Entry* b){return a->order<b->order;});
    std::vector<TrackedBlock> out;
    for(const auto* e:settled)out.push_back(e->block);
    return out;
}

void BlockTracker::relocate(uint64_t id,float u0,float v0,float u1,float v1){
    for(auto& e:entries_)if(e.block.id==id){
        for(auto& x:e.extents){const float du=u0-e.block.u0,dv=v0-e.block.v0;x.u0+=du;x.u1+=du;x.v0+=dv;x.v1+=dv;} // (the earlier reads went with it)
        e.block.u0=u0;e.block.v0=v0;e.block.u1=u1;e.block.v1=v1;
        return;
    }
}

void BlockTracker::reset(){entries_.clear();orderCounter_=0;}

} // namespace veyra::engine::screentext
