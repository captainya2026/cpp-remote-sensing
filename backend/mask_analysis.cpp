#include "mask_analysis.hpp"
#include <opencv2/imgproc.hpp>

MaskComparison compare_masks(const cv::Mat& first,const cv::Mat& second) {
    if(first.empty() || first.size()!=second.size() || first.type()!=CV_8UC1 || second.type()!=CV_8UC1)
        throw std::invalid_argument("Expected two equally sized single-channel masks");
    MaskComparison result;
    result.classes.create(first.size(),CV_8U);
    for(int y=0;y<first.rows;++y) {
        const auto* a=first.ptr<unsigned char>(y);
        const auto* b=second.ptr<unsigned char>(y);
        auto* out=result.classes.ptr<unsigned char>(y);
        for(int x=0;x<first.cols;++x) {
            if((a[x]!=0 && a[x]!=255) || (b[x]!=0 && b[x]!=255))
                throw std::invalid_argument("Expected binary pixels");
            out[x]=(a[x]?2:0)+(b[x]?1:0);
            ++result.counts[out[x]];
        }
    }
    cv::Mat labels;
    result.shared_regions=cv::connectedComponents(result.classes==3,labels,8)-1;
    return result;
}
