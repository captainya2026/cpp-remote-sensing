#include "survey_algorithms.hpp"
#include <httplib.h>
#include <opencv2/imgcodecs.hpp>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <iomanip>
#include <process.h>
#include <random>
#include <mutex>
#include <set>
namespace {
using namespace survey;
using namespace std;
namespace fs=std::filesystem;
using Req=httplib::Request;
using Res=httplib::Response;
string esc(const string& s){
    string out;
    for(char c:s){
        if(c=='<')out+="&lt;";
        else if(c=='>')out+="&gt;";
        else if(c=='&')out+="&amp;";
        else if(c=='"')out+="&quot;";
        else out+=c;
    }
    return out;
}
string num(double v,int digits=2){
    if(!isfinite(v))return "—";
    ostringstream s;s<<fixed<<setprecision(digits)<<v;return s.str();
}
string field(const Req& r,string k){return r.form.has_field(k)?r.form.get_field(k):"";}
int integer(const Req& r,string k,int def,int lo,int hi){
    auto s=field(r,k);
    if(s.empty())return def;
    size_t pos=0;
    int v=stoi(s,&pos);
    if(pos!=s.size()||v<lo||v>hi)throw invalid_argument("参数超出范围");
    return v;
}
string file(const Req& r,string k){
    return r.form.has_file(k)?r.form.get_file(k).content:"";
}
struct Scratch {
    fs::path dir;
    Scratch(){
        dir=fs::temp_directory_path()/("survey-"+to_string(random_device{}())+"-"+to_string(random_device{}()));
        if(!fs::create_directory(dir))throw runtime_error("无法创建临时目录");
    }
    ~Scratch(){error_code ec;fs::remove_all(dir,ec);}
    void put(string name,const string& body){
        ofstream f(dir/name,ios::binary);f<<body;
        if(!f)throw runtime_error("无法写入临时数据");
    }
    string get(string name){
        ifstream f(dir/name,ios::binary);
        if(!f)throw runtime_error("分析结果缺失");
        return string(istreambuf_iterator<char>(f),{});
    }
    void load(){
        fs::path base=fs::u8path(REMOTE_WEB_DIR).parent_path();
        auto exe=base/"build/gis-env/Scripts/python.exe";
        auto script=base/"workbench_data.py";
        auto quote=[](const fs::path& p){return L"\""+p.wstring()+L"\"";};
        if(_wspawnl(_P_WAIT,exe.c_str(),quote(exe).c_str(),quote(script).c_str(),quote(dir).c_str(),nullptr)!=0)
            throw runtime_error(fs::exists(dir/"error")?get("error"):"无法载入数据，请检查 GIS 环境");
    }
};
cv::Mat decode(const string& bytes,int mode){
    auto m=cv::imdecode(vector<uchar>(bytes.begin(),bytes.end()),mode);
    if(m.empty()||m.total()>16000000)throw invalid_argument("影像无效或超过 1600 万像素");
    return m;
}
string figure(const cv::Mat& m,string label){
    vector<uchar> bytes;
    cv::imencode(".png",m,bytes);
    string url="data:image/png;base64,"+httplib::detail::base64_encode(string(bytes.begin(),bytes.end()));
    return "<figure><figcaption>"+label+" · <a download='"+label+".png' href='"+url+"'>下载 PNG</a></figcaption><img alt='"+label+"' src='"+url+"'></figure>";
}
const string head=R"html(<!doctype html><html lang="zh-CN"><meta charset=utf-8><meta name=viewport content="width=device-width,initial-scale=1"><title>联合分析工作台</title>
<link rel=stylesheet href=/app.css><style>
body{background:white;margin:auto;max-width:1100px;padding:clamp(12px,3vw,34px);font-size:15px}
nav{display:flex;gap:1rem;flex-wrap:wrap;border-bottom:1px solid var(--line);padding-bottom:16px}
nav a{text-decoration:none;padding:.4rem 0}nav a[aria-current]{font-weight:bold;border-bottom:3px solid var(--accent)}
section{padding-block:1rem;border-bottom:1px solid var(--line)}
h2{margin-top:1rem}h3{margin-top:1.6rem}p,small{color:var(--muted)}
label{min-width:0;max-width:100%;font-size:14px}form{gap:1rem;background:#eff6f9;padding:1rem;border-radius:10px}
figure{margin:1rem 0}figure img{width:100%;object-fit:contain;background:#eef5f6}
table{width:100%;border-collapse:collapse;font-variant-numeric:tabular-nums}
td,th{text-align:left;padding:.6rem;border-bottom:1px solid var(--line)}th{background:#def3f0}
.pair{display:grid;grid-template-columns:1fr 1fr;gap:1rem}.scroll{overflow:auto}
summary{cursor:pointer;color:var(--accent);padding:.6rem 0}
@media(max-width:620px){.pair{grid-template-columns:1fr}}
@media print{nav,form,button,summary,a{display:none}figure,tr{break-inside:avoid}}
</style><body>)html";
string page(bool farm){
    string a=farm?"":" aria-current=page",b=farm?" aria-current=page":"";
    return head+"<nav><a href='/survey'"+a+">城乡空间调查</a><a href='/survey/farm'"+b+
        ">智慧农业</a><a href='/studio.html'>返回双案例工作台</a></nav>"+
        (farm?R"html(<h2>作物分类与单产预测</h2>
<p>直接运行 AGIcam 春小麦与冬小麦试验，或同时上传下列三类资料。影像文件名以 YYYY-MM-DD 开头，地块边界为 WGS84，属性 plot 对应调查表编号。</p>
<form method=post enctype=multipart/form-data>
<label>多期 GeoTIFF（至少三期）<input name=series type=file multiple accept=".tif,.tiff"></label>
<label>地块 GeoJSON<input name=plots type=file accept=".json,.geojson"></label>
<label>调查 CSV<input name=labels type=file accept=".csv"></label>
<label>红光波段<input name=red type=number min=1 max=100 value=3></label>
<label>近红外波段<input name=nir type=number min=1 max=100 value=4></label>
<label>KNN 邻居数<input name=k type=number value=3 min=1 max=31></label>
<button>分类并估产</button></form>
<p>调查表列名为 plot,crop,yield_kg_ha。每类至少四个有实测单产的训练地块，待测地块留空后两列。</p>)html":
R"html(<h2>城乡地物提取与空间分析</h2>
<p>默认使用艾姆斯样例。也可以输入已有项目的数字编号，或上传一幅航拍图新建三项提取项目。首次运行需等待模型计算。</p>
<form method=post enctype=multipart/form-data>
<label>已有项目编号<input name=project type=number min=1 placeholder="如 1"></label>
<label>新影像（最大 10 MB）<input name=upload type=file accept="image/*,.tif,.tiff"></label>
<label>采集日期<input name=date type=date></label>
<label>最小斑块（像素）<input name=minimum type=number min=1 max=100000 value=12></label>
<label>道路闭运算半径<input name=radius type=number min=0 max=15 value=2></label>
<label>建筑填孔上限（像素）<input name=holes type=number min=0 max=10000 value=20></label>
<label>方形像元边长（米，可选）<input name=gsd type=number min=.001 step=any max=10000></label>
<label>核验对象<select name=layer><option value=0>建筑物</option><option value=1>耕地</option><option value=2>道路</option></select></label>
<label>同网格二值真值（可选）<input type=file name=truth accept=".png,.tif,.tiff"></label>
<button>运行联合调查</button></form>)html");
}
string urban(const Req& r,Scratch& tmp){
    int id=integer(r,"project",0,1,2147483647);
    int minSize=integer(r,"minimum",12,1,100000), radius=integer(r,"radius",2,0,15);
    int hole=integer(r,"holes",20,0,10000),layer=integer(r,"layer",0,0,2);
    double gsd=0;
    if(!field(r,"gsd").empty()){
        gsd=stod(field(r,"gsd"));
        if(!(gsd>=.001&&gsd<=10000))throw invalid_argument("请检查像元边长");
    }
    auto upload=file(r,"upload");
    if(!upload.empty()){
        if(id||upload.size()>10485760)throw invalid_argument("请单独上传不超过 10 MB 的新影像");
        tmp.put("upload",upload);
    }
    tmp.put("project",to_string(id));
    tmp.put("name",upload.empty()?"艾姆斯联合调查":"城乡联合调查");
    tmp.put("date",field(r,"date"));
    tmp.load();
    auto base=decode(tmp.get("base"),cv::IMREAD_COLOR);
    array<cv::Mat,3> masks,raw;
    array<Regions,3> stats;
    const string labels[]={"建筑物","耕地","道路"};
    cv::Scalar colors[]={{79,93,239},{98,190,63},{251,158,25}};
    auto map=base.clone();
    string rows,details;
    for(int i=0;i<3;i++){
        raw[i]=decode(tmp.get(to_string(i)),cv::IMREAD_GRAYSCALE)>0;
        if(raw[i].size()!=base.size())throw invalid_argument("图层网格不匹配");
        masks[i]=raw[i].clone();
        auto s=stats[i]=clean(masks[i],minSize,i==2?radius:0,i==0?hole:0);
        map.setTo(colors[i],masks[i]);
        rows+="<tr><td>"+labels[i]+"</td><td>"+to_string(cv::countNonZero(raw[i]))+"</td><td>"+to_string(s.pixels)+
              "</td><td>"+num(100.*s.pixels/base.total(),3)+"%</td><td>"+to_string(s.count)+"</td><td>"+
              (gsd?num(s.pixels*gsd*gsd):"—")+"</td><td>"+num(s.perimeter,0)+"</td></tr>";
        details+="<h3>"+labels[i]+"</h3><div class=pair>"+figure(raw[i],labels[i]+"原始掩膜")+figure(masks[i],labels[i]+"后处理")+"</div>";
    }
    cv::addWeighted(base,.35,map,.65,0,map);
    string html="<section><h2>"+esc(tmp.get("title"))+"</h2><p>最小斑块 "+to_string(minSize)+" px · 道路闭运算半径 "+to_string(radius)+
       " px · 建筑填孔上限 "+to_string(hole)+" px</p>"+figure(map,"红色建筑 · 绿色耕地 · 蓝色道路")+
       "<div class=scroll><table><tr><th>类别</th><th>原始像素</th><th>处理后</th><th>覆盖率</th><th>斑块</th><th>面积 m²</th><th>周长 px</th></tr>"+rows+
       "</table></div><p>各层独立计数，覆盖率可重叠。面积仅在提供有效方形像元边长时换算。模型候选可能存在漏检。</p></section>";
    cv::Mat conflict=masks[0]&masks[1],overlay=base.clone();
    overlay.setTo(cv::Scalar(210,25,250),conflict);
    cv::Mat density,heat;
    cv::blur(masks[0],density,{65,65});
    cv::applyColorMap(density,heat,cv::COLORMAP_VIRIDIS);
    cv::addWeighted(base,.4,heat,.6,0,heat);
    html+="<section><h2>空间关系</h2><p>建筑与耕地重叠 "+to_string(cv::countNonZero(conflict))+
        " px · 最大耕地斑块占耕地 "+num(100*survey::ratio(stats[1].largest,stats[1].pixels))+" %"+
        " · 与道路接触或相邻的耕地像素 ";
    cv::Mat neighbor;
    cv::dilate(masks[2],neighbor,cv::Mat());
    html+=to_string(cv::countNonZero(neighbor&masks[1]))+"</p>";
    if(stats[2].pixels && stats[0].pixels){
        cv::Mat distance;
        cv::distanceTransform(~masks[2],distance,cv::DIST_L2,cv::DIST_MASK_PRECISE);
        double avg=cv::mean(distance,masks[0])[0];
        html+="<p>建筑像素至最近道路的平均直线距离 "+num(avg)+" px"+(gsd?" · "+num(avg*gsd)+" m":"")+"，不代表通行距离。</p>";
    }
    html+="<div class=pair>"+figure(overlay,"紫色为分类冲突区")+figure(heat,"建筑密度 · 65 × 65 窗口，黄色较密")+"</div></section>";
    html+="<section><h2>精度核验</h2>";
    string bytes=file(r,"truth");
    if(bytes.empty())html+="<p>请上传同尺寸、已对齐的黑白真值掩膜。未提供真值，无法判断处理后精度是否提升。</p>";
    else {
        auto truth=decode(bytes,cv::IMREAD_GRAYSCALE);
        if(truth.size()!=base.size()||cv::countNonZero((truth!=0)&(truth!=255)))
            throw invalid_argument("参考掩膜必须与原图同尺寸，取值为 0、255");
        html+="<table><tr><th>"+labels[layer]+"</th><th>准确率</th><th>精确率</th><th>召回率</th><th>F1</th><th>IoU</th></tr>";
        for(int stage=0;stage<2;stage++){
            auto q=compare(stage?masks[layer]:raw[layer],truth);
            html+=stage?"<tr><td>后处理</td>":"<tr><td>原始</td>";
            for(double v:q.measures())html+="<td>"+num(v,4)+"</td>";
            html+="</tr>";
        }
        cv::Mat errors=base.clone();
        errors.setTo(cv::Scalar(10,30,245),masks[layer]>truth);
        errors.setTo(cv::Scalar(245,120,30),masks[layer]<truth);
        html+="</table>"+figure(errors,"处理后红色误检 · 蓝色漏检");
    }
    return html+"</section><h2>独立图层对照</h2>"+details;
}
string chart(const vector<Plot>& all){
    string svg="<h3>待测地块 NDVI 曲线</h3><p>横轴按观测期排列，每条线代表一个地块，最多显示前 30 块。</p>"
        "<svg role='img' aria-label='植被指数时序' viewBox='0 0 700 210' style='width:100%;background:#f2f8fa'>";
    for(int v:{1,0,-1}){
        string y=to_string(95-80*v);
        svg+="<path d='M40 "+y+"h640' stroke='#c7dce2'/><text x='9' y='"+y+"'>"+to_string(v)+"</text>";
    }
    int index=0;
    for(auto& p:all)if(p.test&&index<30){
        svg+="<polyline fill='none' stroke='hsl("+to_string(155+index++*7)+",65%,35%)' stroke-width='2' opacity='.72' points='";
        for(size_t j=0;j<p.ndvi.size();++j)
            svg+=num(40.+640.*j/(p.ndvi.size()-1))+","+num(95.-80.*p.ndvi[j])+" ";
        svg+="'><title>"+esc(p.id)+"</title></polyline>";
    }
    return svg+"<text x='40' y='202'>第 1 期</text><text x='600' y='202'>第 "+to_string(all[0].ndvi.size())+" 期</text></svg>";
}
string farmReport(const Req& r,Scratch& tmp){
    int k=integer(r,"k",3,1,31),red=integer(r,"red",3,1,100),nir=integer(r,"nir",4,1,100);
    set<string> dates;
    for(auto& [key,v]:r.form.files)if(key=="series"&&!v.content.empty()){
        string day=v.filename.substr(0,10);
        if(day.size()!=10 || day.find_first_not_of("0123456789-")!=string::npos || !dates.insert(day).second)
            throw invalid_argument("请使用不同的 YYYY-MM-DD 日期前缀");
        tmp.put(day+".tif",v.content);
    }
    auto labels=file(r,"labels"),plots=file(r,"plots");
    if(!dates.empty()||!labels.empty()||!plots.empty()){
        if(dates.size()<3||labels.empty()||plots.empty()||red==nir)throw invalid_argument("请提供至少三期影像、调查表及地块边界，并选用不同波段");
        tmp.put("labels",labels);tmp.put("plots",plots);
        tmp.put("red",to_string(red));tmp.put("nir",to_string(nir));
    }
    tmp.load();
    vector<Plot> all;
    istringstream input(tmp.get("series"));
    string line;
    while(getline(input,line)){
        istringstream row(line);
        Plot p;
        string y,flag;
        getline(row,p.id,'\t');getline(row,p.crop,'\t');getline(row,y,'\t');getline(row,flag,'\t');
        p.test=flag=="1";p.yield=y=="-"?NAN:stod(y);
        double x;
        while(row>>x)p.ndvi.push_back(x);
        if(p.ndvi.size()<3||(!all.empty()&&p.ndvi.size()!=all.front().ndvi.size()))throw invalid_argument("时序长度不一致");
        all.push_back(p);
    }
    CropModel model(all);
    DecisionTree tree(all);
    int tested=0,known=0,correct[3]={};
    Errors errors[3][2];
    string classes,yields;
    for(auto& p:all)if(p.test){
        ++tested;
        if(!p.crop.empty())++known;
        classes+="<tr><td>"+esc(p.id)+"</td><td>"+esc(p.crop.empty()?"—":p.crop)+"</td>";
        yields+="<tr><td>"+esc(p.id)+"</td><td>"+num(p.yield,1)+"</td>";
        for(int j=0;j<3;++j){
            auto label=j==2?tree.classify(p.ndvi):model.classify(p.ndvi,j?k:0);
            correct[j]+=label==p.crop;
            classes+="<td>"+esc(label)+"</td>";
            for(int t=0;t<2;t++){
                double estimate=model.predict(p.ndvi,label,t!=0);
                errors[j][t].add(p.yield,estimate);
                yields+="<td>"+num(estimate,1)+"</td>";
            }
        }
        classes+="</tr>";yields+="</tr>";
    }
    if(!tested)throw invalid_argument("待预测地块请留空作物名称");
    string html="<h2>智慧农业 · 分类与估产报告</h2><p>"+string(dates.empty()?
        "AGIcam 2022 · 春小麦与冬小麦 · 按品种留出，8 周 NDVI · <a href='https://zenodo.org/records/17970104'>数据来源</a>":
        "自有多期影像 · 按地块取 NDVI 中位数")+
        " · 训练 "+to_string(all.size()-tested)+" 块 · 测试 "+to_string(tested)+" 块</p>";
    html+=chart(all)+"<h3>作物分类</h3><p>最近质心准确率 "+num(100*survey::ratio(correct[0],known))+" % · KNN（K="+to_string(k)+"）准确率 "+num(100*survey::ratio(correct[1],known))+
          " % · 决策树 "+num(100*survey::ratio(correct[2],known))+" %</p><div class=scroll><table><tr><th>地块</th><th>调查类别</th><th>最近质心</th><th>KNN</th><th>决策树</th></tr>"+classes+"</table></div>";
    html+="<h3>单产模型对比</h3><p>单变量使用 NDVI 均值，多变量增加峰值。按预测类别分别回归。缺少真值、训练地块不足、特征线性相关或负预测值显示为 —。</p>"
          "<div class=scroll><table><tr><th>分类及回归</th><th>有效对照</th><th>MAE</th><th>RMSE</th><th>R²</th></tr>";
    for(int j=0;j<3;j++)for(int t=0;t<2;t++){
        auto& e=errors[j][t];
        html+="<tr><td>"+string(j==2?"决策树":j?"KNN":"最近质心")+(t?" + 多变量":" + 单变量")+"</td><td>"+to_string(e.n)+"</td><td>"+
              num(survey::ratio(e.absolute,e.n))+"</td><td>"+num(sqrt(survey::ratio(e.squared,e.n)))+"</td><td>"+num(e.r2(),4)+"</td></tr>";
    }
    return html+"</table></div><h3>各地块单产 · kg/ha</h3><div class=scroll><table><tr><th>地块</th><th>实测</th><th>质心单变量</th><th>质心多变量</th><th>KNN 单变量</th><th>KNN 多变量</th><th>树单变量</th><th>树多变量</th></tr>"+yields+"</table></div>";
}
void serve(const Req& req,Res& res){
    bool farm=req.path=="/survey/farm";
    string body=page(farm);
    if(!farm && req.method=="GET" && req.has_param("project")){
        auto id=req.get_param_value("project");
        auto pos=body.find("name=project");
        if(pos!=string::npos&&!id.empty()&&id.size()<=10&&id.find_first_not_of("0123456789")==string::npos)
            body.insert(pos,"value='"+id+"' ");
    }
    if(req.method=="POST"){
        static mutex gate;
        unique_lock<mutex> lock(gate,try_to_lock);
        if(!lock){res.status=409;body+="<p>仍有一项联合分析在运行，请稍后再试。</p>";}
        else try{
            Scratch tmp;
            auto result=farm?farmReport(req,tmp):urban(req,tmp);
            string report=head+result+"</body></html>";
            body+="<section><a download='survey-report.html' href='data:text/html;base64,"+
                httplib::detail::base64_encode(report)+"'>下载独立 HTML 报告</a></section>"+result;
        }catch(const exception& e){
            res.status=400;
            body+="<p role=alert>未完成分析 · "+esc(e.what())+"</p>";
        }
    }
    res.set_header("Cache-Control","no-store");
    res.set_content(body+"</body></html>","text/html; charset=utf-8");
}
}
void register_workbench(httplib::Server& server){
    for(auto route:{"/survey","/survey/farm"}){
        server.Get(route,serve);
        server.Post(route,serve);
    }
}
