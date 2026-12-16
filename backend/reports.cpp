#include "evaluation.hpp"
#include "database.hpp"
#include "geodata.hpp"
#include <httplib.h>
#include <opencv2/imgcodecs.hpp>
#include <json.hpp>
#include <sstream>
#include <iomanip>
namespace remote {
using namespace std;
using Json=nlohmann::json;
class Transaction {
    Database& db;
public:
    explicit Transaction(Database& db):db(db){db.exec("BEGIN IMMEDIATE");}
    ~Transaction(){if(!sqlite3_get_autocommit(db.db))sqlite3_exec(db.db,"ROLLBACK",nullptr,nullptr,nullptr);}
    Transaction(const Transaction&)=delete;
    void commit(){db.exec("COMMIT");}
};
static string escapeHtml(const string& text){
    string out;
    for(char c:text)out+=c=='<'?"&lt;":c=='>'?"&gt;":c=='&'?"&amp;":string(1,c);
    return out;
}
static string score(double x){
    if(!isfinite(x))return "无定义";
    ostringstream s;s<<fixed<<setprecision(4)<<x;return s.str();
}
static string generate(Database& db,const httplib::Request& r,string key){
    bool building=key[0]=='B';
    Statement task(db.db,building?
      "SELECT '建筑物提取',image_id,result FROM tasks WHERE id=? AND state='completed' AND requested_threshold='buildings'":
      "SELECT kind,params,result FROM runs WHERE id=? AND status='完成' AND kind IN ('道路提取','耕地提取','变化监测')");
    task.bind(1,stoll(key.substr(1)));
    if(!task.step())throw invalid_argument("任务未完成或已删除");
    bool change=task.text(0)=="变化监测";
    auto ids=building?Json::array({task.number(1)}):Json::parse(task.text(1));
    auto bytes=task.bytes(2);
    auto img=cv::imdecode(vector<uchar>(bytes.begin(),bytes.end()),cv::IMREAD_COLOR);
    if(img.empty())throw invalid_argument("无法读取结果");
    auto raw=r.form.get_field("roi");
    vector<cv::Point> points;
    if(!raw.empty())for(auto& point:Json::parse(raw))points.emplace_back(point.at(0).get<int>(),point.at(1).get<int>());
    auto valid=audit::zone(img.size(),points);
    cv::Mat prediction;
    string sources;
    double area=NAN;
    for(auto& id:ids){
        Statement q(db.db,"SELECT name,captured,original FROM images WHERE id=?");
        q.bind(1,id.get<Id>());
        if(!q.step())throw invalid_argument("原图已删除");
        sources+=" #"+id.dump()+" "+escapeHtml(q.text(0)+" "+q.text(1));
        if(id==ids.front()){
            GeoRaster geo(q.bytes(2));
            if(geo.size!=img.size())throw invalid_argument("原图网格与结果不一致");
            valid&=geo.valid();area=geo.pixelArea();
        }
    }
    if(change){
        cv::Mat blank;cv::inRange(img,cv::Scalar(),cv::Scalar(),blank);valid.setTo(0,blank);
        cv::Mat neutral;cv::inRange(img,cv::Scalar(43,113,235),cv::Scalar(43,113,235),prediction);
        cv::inRange(img,cv::Scalar(209,125,38),cv::Scalar(209,125,38),neutral);prediction|=neutral;
    }else cv::extractChannel(img,prediction,0);
    int n=cv::countNonZero(valid);
    if(!n)throw invalid_argument("没有有效像素");
    cv::Mat clipped=prediction&valid;
    auto stats=survey::regions(clipped,1);
    double fraction=double(stats.pixels)/n;
    ostringstream html;
    html<<"<!doctype html><html lang=zh-CN><meta charset=utf-8><title>空间分析报告 "<<key
        <<"</title><style>body{max-width:800px;margin:6vh auto;color:#173949;font:16px/1.9 Microsoft YaHei,sans-serif;padding:20px}h1,h2{color:#006963}td,th{border:1px solid #aacccd;padding:8px 18px}table{border-collapse:collapse}</style>"
        <<"<h1>"<<task.text(0)<<" · "<<key<<"</h1><p>输入影像 "<<sources<<"</p>"
        <<"<p>范围 "<<(points.empty()?"全图":escapeHtml(raw))<<"　网格 "<<img.cols<<" × "<<img.rows<<"</p>"
        <<"<h2>"<<(change?"新增与减少建筑合计":"候选前景")<<"</h2>"
        <<"<svg viewBox='0 0 600 16'><rect width='600' height='16' fill='#e0ecef'/><rect width='"<<600*fraction<<"' height='16' fill='#00857a'/></svg>"
        <<"<p>覆盖率 "<<fixed<<setprecision(2)<<100*fraction<<"%　前景 "<<stats.pixels<<" / 有效 "<<n<<" 像素</p>"
        <<"<p>八邻域斑块 "<<stats.count<<"　最大斑块 "<<stats.largest<<" 像素　栅格边界长 "<<stats.perimeter<<" 像素边</p>";
    if(isfinite(area))html<<"<p>投影面积 "<<area*stats.pixels<<" m²</p>";
    else html<<"<p>缺少投影平面尺度，未换算平方米。</p>";
    if(r.form.has_file("truth")){
        auto file=r.form.get_file("truth");
        auto ref=cv::imdecode(vector<uchar>(file.content.begin(),file.content.end()),cv::IMREAD_UNCHANGED);
        auto m=audit::evaluate(prediction,ref,valid);
        html<<"<h2>参考掩膜评价</h2><p>"<<escapeHtml(file.filename)<<"　行是实测，列是预测。</p>"
            <<"<table><tr><th>类别<th>预测前景<th>预测背景<tr><th>实测前景<td>TP "<<m.tp<<"<td>FN "<<m.fn
            <<"<tr><th>实测背景<td>FP "<<m.fp<<"<td>TN "<<m.tn<<"</table>"
            <<"<p>IoU "<<score(m.iou)<<"　Precision "<<score(m.precision)<<"　Recall "<<score(m.recall)
            <<"</p><p>F1 "<<score(m.f1)<<"　Accuracy "<<score(m.accuracy)<<"　Kappa "<<score(m.kappa)<<"</p>";
    }else html<<"<p>未提供参考掩膜，无法评价精度。</p>";
    return html.str()+"<p>统计限于所选有效区。斑块数不等同于地物数量。</p></html>";
}
}
void register_reports(httplib::Server& server){
    using namespace remote;
    Database db;
    db.exec("CREATE TABLE IF NOT EXISTS analysis_reports(id INTEGER PRIMARY KEY AUTOINCREMENT,job TEXT NOT NULL,body TEXT NOT NULL,created TEXT DEFAULT CURRENT_TIMESTAMP);"
            "CREATE INDEX IF NOT EXISTS report_job ON analysis_reports(job,id DESC)");
    server.Post(R"(/desk/report/([BS][0-9]{1,18}))",[](const httplib::Request& r,httplib::Response& res){
        try{
            Database conn;
            auto key=r.matches[1].str();
            auto body=generate(conn,r,key);
            Transaction tx(conn);
            Statement add(conn.db,"INSERT INTO analysis_reports(job,body) VALUES(?,?)");
            add.bind(1,key);add.bind(2,body);add.step();
            auto id=sqlite3_last_insert_rowid(conn.db);
            tx.commit();res.set_content(Json{{"id",id}}.dump(),"application/json");
        }catch(const exception& e){res.status=400;res.set_content(Json{{"error",e.what()}}.dump(-1,' ',false,Json::error_handler_t::replace),"application/json");}
    });
    server.Get("/desk/reports",[](const httplib::Request&,httplib::Response& res){
        Database conn;Statement q(conn.db,"SELECT id,job,created FROM analysis_reports ORDER BY id DESC");
        Json list=Json::array();while(q.step())list.push_back({q.number(0),q.text(1),q.text(2)});
        res.set_content(list.dump(),"application/json");
    });
    server.Get(R"(/desk/report/([0-9]{1,18}))",[](const httplib::Request& r,httplib::Response& res){
        Database conn;Statement q(conn.db,"SELECT body FROM analysis_reports WHERE id=?");
        q.bind(1,stoll(r.matches[1].str()));if(!q.step()){res.status=404;return;}
        res.set_header("Content-Security-Policy","default-src 'none'; style-src 'unsafe-inline'");
        res.set_content(q.text(0),"text/html; charset=utf-8");
    });
    server.Delete(R"(/desk/report/([0-9]{1,18}))",[](const httplib::Request& r,httplib::Response& res){
        Database conn;Statement q(conn.db,"DELETE FROM analysis_reports WHERE id=?");
        q.bind(1,stoll(r.matches[1].str()));q.step();res.status=204;
    });
}
