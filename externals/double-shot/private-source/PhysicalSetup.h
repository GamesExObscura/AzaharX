// SPDX-License-Identifier: MIT
#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <string>
#include <string_view>

namespace doubleshot::setup {
struct Rect {
    int left{},top{},right{},bottom{};
    constexpr bool Contains(int x,int y)const{return x>=left&&x<right&&y>=top&&y<bottom;}
};
constexpr Rect Menu{714,12,834,50},Address{20,138,676,182},Code{20,208,676,252},Reveal{690,208,834,252};
constexpr Rect Connect{20,270,275,318},Disconnect{291,270,546,318},Forget{562,270,834,318};
constexpr Rect Tab(unsigned i){return {20+int(i)*277,66,280+int(i)*277,108};}
enum class Field {None,Address,Code};
enum class Action {Character,Backspace,Shift,Clear,Cancel,Done};
struct Key {Rect area;Action action{};char value{};};
constexpr auto Keys(){
    std::array<Key,44> result{};
    constexpr std::array<std::string_view,4> rows{"1234567890","qwertyuiop","asdfghjkl<","^zxcvbnm-_"};
    for(unsigned r=0;r<4;++r)for(unsigned c=0;c<10;++c){
        const char value=rows[r][c];
        result[r*10+c]={{20+int(c)*81,260+int(r)*40,97+int(c)*81,296+int(r)*40},
            value=='<'?Action::Backspace:value=='^'?Action::Shift:Action::Character,value};
    }
    result[40]={{20,424,145,468},Action::Character,'.'};
    result[41]={{157,424,300,468},Action::Clear,0};
    result[42]={{312,424,558,468},Action::Cancel,0};
    result[43]={{570,424,834,468},Action::Done,0};
    return result;
}
inline constexpr auto Keyboard=Keys();
class Editor {
public:
    Field field{Field::None};bool capitals{};
    std::string value;
    bool Active()const{return field!=Field::None;}
    void Begin(Field next,std::string text){field=next;capitals=false;text.resize(std::min(text.size(),Limit()));value=original_=std::move(text);}
    std::size_t Limit()const{return field==Field::Address?15:32;}
    bool Allowed(char c)const{
        const bool digit=c>='0'&&c<='9';
        return field==Field::Address?(digit||c=='.'):
            field==Field::Code&&(digit||(c>='a'&&c<='z')||(c>='A'&&c<='Z')||c=='-'||c=='_');
    }
    bool Enabled(const Key& key)const{
        return Active()&&(key.action!=Action::Character?key.action!=Action::Shift||field==Field::Code:Allowed(key.value));
    }
    bool Apply(const Key& key){
        if(!Enabled(key))return false;
        switch(key.action){
        case Action::Character:{char c=key.value;if(capitals&&c>='a'&&c<='z')c=char(c-'a'+'A');
            if(value.size()<Limit())value+=c;break;}
        case Action::Backspace:if(!value.empty())value.pop_back();break;
        case Action::Shift:capitals=!capitals;break;
        case Action::Clear:value.clear();break;
        case Action::Cancel:value=original_;field=Field::None;break;
        case Action::Done:field=Field::None;break;
        }
        return true;
    }
    void Finish(bool commit){if(!commit)value=original_;field=Field::None;}
    std::string Label(const Key& key)const{
        switch(key.action){
        case Action::Backspace:return "Back";
        case Action::Shift:return capitals?"abc":"ABC";
        case Action::Clear:return "Clear";
        case Action::Cancel:return "Cancel";
        case Action::Done:return "Done";
        default:{char c=key.value;if(capitals&&c>='a'&&c<='z')c=char(c-'a'+'A');return std::string(1,c);}
        }
    }
private:
    std::string original_;
};
}
