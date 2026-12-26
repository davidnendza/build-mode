// strict.h: test_strict <xml files...> lets every real one through; crafted ones (built in) must be refused.
#include "../../src/strict.h"
#include "../../src/xtag.h"
#include <random>
#include "../../src/parts_table.h"
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <map>
#include <sstream>
#include <chrono>
std::map<std::string,int> nv;
int cells(std::string_view d){auto i=nv.find(std::string(d)); return i==nv.end()?1:i->second;}
int main(int ac,char**av){
  for(auto&p:parts::kParts)nv[p.xml_d?p.xml_d:""]=std::max(int(p.nvox),1);
  std::string e; int bad=0;
  const std::string P="<?xml version=\"1.0\" encoding=\"UTF-8\"?>",O="<o r=\"1,0,0,0,1,0,0,0,1\" sc=\"6\"><vp x=\"1\"/></o>",C="<c>"+O+"</c>";
  auto v=[&](std::string c,std::string more="",std::string attr="",std::string head="<authors/>",std::string links=""){return P+"<vehicle data_version=\"3\" bodies_id=\"9\""+attr+">"+head+"<bodies><body unique_id=\"2\"><components>"+c+"</components></body>"+more+"</bodies><logic_node_links>"+links+"</logic_node_links></vehicle>";};
  std::string deep,many; for(int i=0;i<200000;i++)deep+="<a>"; for(int i=0;i<200000;i++)deep+="</a>";
  std::string aw; for(int i=0;i<10000;i++)aw+="<c d=\"radar_advanced_awacs\">"+O+"</c>";
  std::vector<std::pair<const char*,std::string>> no={
   {"PI quote",v("<c>"+O+"<?x ' ?></c><c d=\"gun_auto\">"+O+"</c><c>"+O+"<?x ' ?></c>")},{"comment",v("<c>"+O+"<!--></c><c d=\"gun_auto\">"+O+"</c><c><!-- --></c>")},
   {"single d",v("<c d='gun_auto'>"+O+"</c>")},{"blank =",v("<c d = \"gun_auto\">"+O+"</c>")},{"dup d",v("<c d=\"01_block\" d=\"gun_auto\">"+O+"</c>")},{"entity d",v("<c d=\"gun&#95;auto\">"+O+"</c>")},
   {"c in c",v("<c>"+O+C+"</c>")},{"two o",v("<c>"+O+O+"</c>")},{"no o",v("<c/>")},{"junk before o",v("<c><z/>"+O+"</c>")},{"body in comps",v(C+"<body/>")},{"two comps",v(C,"<body><components>"+C+"</components><components>"+C+"</components></body>")},
   {"two vp",v("<c><o r=\"1,0,0,0,1,0,0,0,1\"><vp x=\"1\"/><vp x=\"2\"/></o></c>")},{"far",v("<c><o><vp x=\"2147483647\"/></o></c>")},{"far text",v("<c><o><vp x=\"1e3\"/></o></c>")},{"r8",v("<c><o r=\"1,0,0,0,1,0,0,0\"><vp/></o></c>")},{"r10",v("<c><o r=\"1,0,0,0,1,0,0,0,1,1\"><vp/></o></c>")},
   {"t 9",v("<c t=\"9\">"+O+"</c>")},{"bodies_id",P+"<vehicle data_version=\"3\" bodies_id=\"-1\"><bodies><body><components>"+C+"</components></body></bodies></vehicle>"},{"uid",v(C,"<body unique_id=\"2147483647\"/>")},{"nan",v("<c><o p=\"nan\"><vp/></o></c>")},{"1e300",v("<c><o p=\"1e300\"><vp/></o></c>")},
   {"deep",v("<c><o>"+deep+"</o></c>")},{"awacs",v(aw)},{"cut",v(C).substr(0,150)},{"text",v(C+"hello")},{"mismatch",v("<c>"+O+"</d>")},{"two roots",v(C)+v(C)},{"two bodies",v(C,"</bodies><bodies>")},{"doctype",P+"<!DOCTYPE a [<!ENTITY b \"c\">]>"+v(C).substr(P.size())},{"empty",""},{"no version",P+"<vehicle><bodies><body><components>"+C+"</components></body></bodies></vehicle>"},{"version 1",P+"<vehicle data_version=\"1\"><bodies><body><components>"+C+"</components></body></bodies></vehicle>"},{"nul",v(C)+std::string(1,'\0')},{"state",P+"<vehicle_state/>"}};
  for(auto&[n,x]:no) if(strict::vehicle(x,50000,cells,e)){printf("LET THROUGH: %s\n",n);bad++;}
  for(auto&x:{v(C),v(C+"\r\n  "),"\xef\xbb\xbf"+v(C),v("<c d=\"microprocessor\"><o r=\"0,0,0,0,0,0,0,0,0\" name='a \"b\" nan'><vp/><microprocessor_definition width=\"1\" length=\"2\" s=\"1e99 '\"><group><components><c type=\"3\"><object id=\"1\"/></c></components></group></microprocessor_definition></o></c>"),v("<c><o custom_name=\"inf\"><vp/></o></c>")}) if(!strict::vehicle(x,50000,cells,e)){printf("REFUSED a good one: %s\n",e.c_str());bad++;}
  for(const char*k:{"bc=\"9E69\"","bc=\"12E45\"","bc2=\"9E69\"","ac=\"8E73\"","gc=\"4E1704,64210E,,x\"","gca=\"6E929A\""}) if(!strict::vehicle(v(std::string("<c><o ")+k+"><vp/></o></c>"),50000,cells,e)){printf("REFUSED a colour %s: %s\n",k,e.c_str());bad++;}
  if(strict::vehicle(v("<c><o mass=\"9E69\"><vp/></o></c>"),50000,cells,e)){puts("LET THROUGH: 9E69 that is no colour");bad++;}
  for(const char*k:{"01e300","1e3000","1E5555"," 1e300","1e300 ","1e300x","&#49;e300","1&#101;300","-1e99","inf"}) if(strict::vehicle(v(std::string("<c><o mass=\"")+k+"\"><vp/></o></c>"),50000,cells,e)){printf("LET THROUGH: number %s\n",k);bad++;}
  if(strict::vehicle(v("<c><o mass=\"1"+std::string(420,'0')+"\"><vp/></o></c>"),50000,cells,e)){puts("LET THROUGH: 420 zeros");bad++;}
  for(const char*k:{"0.1","-3","1e-40","information","n","1e5"}) if(!strict::vehicle(v(std::string("<c><o mass=\"")+k+"\"><vp/></o></c>"),50000,cells,e)){printf("REFUSED number %s: %s\n",k,e.c_str());bad++;}
  { std::string in="<vehicle data_version=\"3\"><bodies><body><components><c d = \"radar\">"+O+"</c></components></body></bodies></vehicle>"; for(const char*h:{"<?xml '?>","<?xml version=\"1.0?>","<?xml \"'?>"}) if(strict::vehicle(std::string(h)+"<vehicle data_version=\"3\" zz='>"+in+"'><bodies><body><components>"+C+"</components></body></bodies></vehicle>",50000,cells,e)){printf("LET THROUGH: first line %s\n",h);bad++;} }
  // xattr reads what is there, whatever the other values look like
  { std::string_view o; struct{const char*tag,*n,*want;} T[]={{"<c zz=' d=\"01_block\"' d=\"radar\">","d","radar"},{"<c zz=\">\" d=\"radar\">","d","radar"},{"<vp zz=\" x=\" x=\"200\"/>","x","200"},{"<vp zz=' x=\"1\"' x=\"200\"/>","x","200"},{"<c d=\"\" t=\"3\">","t","3"},{"<c d='radar'>","d",nullptr},{"<c xd=\"a\">","d",nullptr},{"<c d=\"a\"","d","a"},{"<c x \t= \"2\" d\n=\"a\">","d","a"},{"<c d = \"a\" d=\"b\">","d","a"},{"<c d","d",nullptr},{"<c d =","d",nullptr},{"<c d = ","d",nullptr}};
    for(auto&k:T){ bool r=xattr(first_tag(k.tag),k.n,o); if(r!=(k.want!=nullptr)||(r&&o!=k.want)){printf("xattr: %s\n",k.tag);bad++;} }
    std::mt19937 g(7); const char*N[]={"d","x","y","r","t","zz","dd","xd","name","unique_id"}; const char*J[]={" ","d","x","=","\"","'",">","/","<","1"," d=\""," x='","\t","&quot;"};
    for(int i=0;i<300000;i++){ std::string s="<c"; std::vector<std::pair<std::string,std::pair<std::string,char>>> at; std::vector<int> ix{0,1,2,3,4,5,6,7,8,9}; std::shuffle(ix.begin(),ix.end(),g); int m=g()%5;
      for(int k=0;k<m;k++){ char q=g()%3?'"':'\''; std::string val; for(int z=g()%6;z>0;z--)val+=J[g()%14]; std::string c; for(char h:val)if(h!=q)c+=h; at.push_back({N[ix[k]],{c,q}}); s+=" ";s+=N[ix[k]];s+="=";s+=q;s+=c;s+=q; } s+=g()%2?">":"/>";
      if(tag_close(s+"<o x=\"9\">",0)!=s.size()){printf("tag_close: %s\n",s.c_str());bad++;}
      for(const char*n:N){ std::string w; bool has=false; for(auto&a:at)if(a.first==n&&a.second.second=='"')has=true,w=a.second.first; bool r=xattr(s,n,o); if(r!=has||(r&&o!=w)){printf("xattr %s in %s\n",n,s.c_str()); if(++bad>10)return 1;} } } }
  // cut and changed anywhere: never a crash
  { std::string g=v(C+"<c d=\"gun_auto\" t=\"2\">"+O+"</c>"); for(size_t i=0;i<g.size();i++){strict::vehicle(std::string_view(g).substr(0,i),50000,cells,e); for(char c:{'"','\'','<','>','/','=','&',' ','\0','x'}){std::string h=g;h[i]=c;strict::vehicle(h,50000,cells,e);}} }
  std::map<std::string,std::pair<int,std::string>> why; int n=0,ok=0; double worst=0; 
  std::vector<std::string> files; for(int i=1;i<ac;i++){ std::string a=av[i]; if(a[0]=='@'){std::ifstream l(a.substr(1));std::string s;while(std::getline(l,s)){while(!s.empty()&&(s.back()=='\r'))s.pop_back();if(!s.empty())files.push_back(s);}} else files.push_back(a);}
  for(auto&f:files){ std::ifstream i(f,std::ios::binary); if(!i)continue; std::stringstream ss; ss<<i.rdbuf(); std::string x=ss.str(); n++; auto t=std::chrono::steady_clock::now(); bool r=strict::vehicle(x,50000,cells,e); worst=std::max(worst,std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-t).count()); if(r)ok++; else {auto&w=why[e]; if(!w.first++)w.second=f;} }
  printf("files %d, through %d, slowest %.0f ms\n",n,ok,worst); for(auto&[w,c]:why)printf("  %4d %s   %s\n",c.first,w.c_str(),c.second.c_str());
  printf(bad?"%d BAD\n":"crafted files: ALL PASSED\n",bad); return bad!=0; }
