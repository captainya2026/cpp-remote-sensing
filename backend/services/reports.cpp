#include "../engine/classification_metrics.hpp"
#include "../engine/evaluation.hpp"
#include "../database/database.hpp"
#include "../gis/geodata.hpp"
#include <httplib.h>
#include <opencv2/imgcodecs.hpp>
#include <json.hpp>
#include <sstream>
#include <iomanip>
namespace remote {
using namespace std;
using Json=nlohmann::json;
static string escapeHtml(const string& text){
    string out;
    for(char c:text)out+=c=='<'?"&lt;":c=='>'?"&gt;":c=='&'?"&amp;":string(1,c);
    return out;
}
static string score(double x){
    if(!isfinite(x))return "无定义";
    ostringstream s;s<<fixed<<setprecision(4)<<x;return s.str();
}
static string farmReport(Database& db,const string& key){
    Statement run(db.db,"SELECT kind,params,detail FROM runs WHERE id=? AND status='完成' "
        "AND kind IN ('作物分类','作物估产','公开分类实验','小麦估产验证','大麦跨年估产','自有影像分类','自有影像估产')");
    run.bind(1,stoll(key.substr(1)));
    if(!run.step())throw invalid_argument("农业记录不存在或尚未完成");
    auto data=Json::parse(run.text(2));
    auto text=[](const Json& x){
        return escapeHtml(x.is_string()?x.get<string>():x.is_null()?string("—"):x.dump());
    };
    ostringstream h;
    h<<"<!doctype html><html lang=zh-CN><meta charset=utf-8><title>农业分析 "<<key
     <<"</title><style>body{margin:5vh auto;max-width:1040px;font:16px/1.8 sans-serif;color:#173949;padding:20px}"
     <<"table{border-collapse:collapse}th,td{padding:6px 14px;border:1px solid #bcd6d8}th{background:#edf8f7}h1{color:#006963}</style>"
     <<"<h1>"<<escapeHtml(run.text(0))<<" · "<<key<<"</h1><p>来源或输入 "<<escapeHtml(run.text(1))<<"</p>";
    if(run.text(0)=="公开分类实验"&&data.contains("matrix")){
        auto summary=audit::classification(data.at("matrix"));
        h<<"<p>测试样本 "<<summary["count"]<<"　准确率 "<<score(summary.at("accuracy").get<double>())
         <<"　宏平均 F1 "<<score(summary.at("macroF1").get<double>())<<"</p>"
         <<"<table><tr><th>类别编号<th>实测样本<th>精确率<th>召回率<th>F1";
        size_t i=0;
        for(auto& row:summary["rows"]){
            h<<"<tr><td>"<<text(data.at("labels").at(i++))<<"<td>"<<row["support"];
            for(auto k:{"precision","recall","f1"})h<<"<td>"<<(row[k].is_null()?"—":score(row.at(k).get<double>()));
        }
        h<<"</table><h2>混淆矩阵</h2><p>行表示实测类别，列表示预测类别。</p><table>";
        for(auto& row:data.at("matrix")){
            h<<"<tr>";
            for(auto& cell:row)h<<"<td>"<<text(cell);
        }
    }else{
        h<<"<table><tr><th>地块或指标<th>字段<th>结果";
        for(auto entry=data.cbegin();entry!=data.cend();++entry){
            const auto& name=entry.key();
            const auto& value=entry.value();
            if(value.is_object()){
                for(auto field=value.cbegin();field!=value.cend();++field)
                    h<<"<tr><th>"<<escapeHtml(name)<<"<td>"<<escapeHtml(field.key())<<"<td>"<<text(field.value());
            }else h<<"<tr><th>"<<escapeHtml(name)<<"<td>—<td>"<<text(value);
        }
    }
    return h.str()+"</table></html>";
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
    if(!raw.empty()){
        auto polygon=Json::parse(raw);
        if(!polygon.is_array()||polygon.size()>128)throw invalid_argument("请检查多边形顶点数");
        for(auto& pt:polygon){
            if(!pt.is_array()||pt.size()!=2||!pt[0].is_number_integer()||!pt[1].is_number_integer()||
               pt[0]<0||pt[0]>=img.cols||pt[1]<0||pt[1]>=img.rows)
                throw invalid_argument("请使用图内的整数列、行坐标");
            points.emplace_back(pt[0].get<int>(),pt[1].get<int>());
        }
    }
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
    auto cells=audit::grid(prediction,valid);
    html<<"<h2>分区覆盖率</h2><p>按影像位置从左上到右下排列。每格以区内有效像素为分母。</p>"
        <<"<svg viewBox='0 0 600 264' role='img' aria-label='九宫格覆盖率'>";
    int best=-1;
    for(int i=0;i<9;++i){
        const auto& cell=cells[i];
        int x=i%3*200,y=i/3*88;
        html<<"<rect x='"<<x<<"' y='"<<y<<"' width='196' height='84' fill='#edf4f6'/>";
        if(cell.valid){
            if(best<0||cell.coverage()>cells[best].coverage())best=i;
            html<<"<rect x='"<<x<<"' y='"<<y+76<<"' width='"<<196*cell.coverage()<<"' height='8' fill='#007a74'/>"
                <<"<text x='"<<x+12<<"' y='"<<y+30<<"'>"<<100*cell.coverage()<<"%</text>"
                <<"<text x='"<<x+12<<"' y='"<<y+58<<"'>"<<cell.foreground<<" / "<<cell.valid<<"</text>";
        }else html<<"<text x='"<<x+12<<"' y='"<<y+38<<"'>无有效像素</text>";
    }
    html<<"</svg>";
    if(best>=0&&cells[best].foreground)html<<"<p>最高覆盖率位于第 "<<best/3+1<<" 行、第 "<<best%3+1<<" 列。并列时显示首格。</p>";
    if(change){
        cv::Mat added,removed;
        cv::inRange(img,cv::Scalar(43,113,235),cv::Scalar(43,113,235),added);
        cv::inRange(img,cv::Scalar(209,125,38),cv::Scalar(209,125,38),removed);
        int plus=cv::countNonZero(added&valid),minus=cv::countNonZero(removed&valid);
        html<<"<p>新增 "<<plus<<"　减少 "<<minus<<"　净变化 "<<plus-minus<<" 像素</p>";
    }
    if(r.form.has_file("truth")){
        auto file=r.form.get_file("truth");
        auto ref=cv::imdecode(vector<uchar>(file.content.begin(),file.content.end()),cv::IMREAD_UNCHANGED);
        auto m=audit::evaluate(prediction,ref,valid);
        html<<"<h2>参考掩膜评价</h2><p>"<<escapeHtml(file.filename)<<"　行是实测，列是预测。</p>"
            <<"<table><tr><th>类别<th>预测前景<th>预测背景<tr><th>实测前景<td>TP "<<m.tp<<"<td>FN "<<m.fn
            <<"<tr><th>实测背景<td>FP "<<m.fp<<"<td>TN "<<m.tn<<"</table>"
            <<"<p>IoU "<<score(m.iou)<<"　Precision "<<score(m.precision)<<"　Recall "<<score(m.recall)
            <<"</p><p>F1 "<<score(m.f1)<<"　Accuracy "<<score(m.accuracy)<<"　Kappa "<<score(m.kappa)<<"</p>"
            <<"<p>特异度 "<<score(m.specificity())<<"　平衡准确率 "<<score(m.balanced())<<"　MCC "<<score(m.mcc())<<"</p>";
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
    server.Get(R"(/desk/farm-report/(S[0-9]{1,18}))",[](const httplib::Request& r,httplib::Response& res){
        try{
            Database conn;
            auto body=farmReport(conn,r.matches[1].str());
            res.set_header("Content-Security-Policy","default-src 'none'; style-src 'unsafe-inline'");
            res.set_content(body,"text/html; charset=utf-8");
        }catch(const exception&){res.status=400;res.set_content("农业记录无法生成报告","text/plain; charset=utf-8");}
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
