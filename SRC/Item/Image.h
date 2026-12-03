#ifndef IMAGE_H
#define IMAGE_H

#pragma once

#include <bitset>
#include <vector>
#include <string>
#include <tuple> 

#include <vtkSmartPointer.h>
#include <vtkImageData.h>
#include <vtkMatrix4x4.h>
#include <vtkProp.h>
#include <vtkLookupTable.h>
#include <vtkImageReader2.h> 
#include <vtkGPUVolumeRayCastMapper.h>
#include <vtkImageReslice.h>
#include <vtkImageMapToColors.h>
#include <vtkImageActor.h>
#include <vtkVolume.h>
#include <vtkVolumeProperty.h>
#include <vtkColorTransferFunction.h>
#include <vtkPiecewiseFunction.h>
#include <vtkImageCast.h>
#include <vtkImageFlip.h>
#include <vtkMedicalImageProperties.h>

class Image {
public:
    explicit Image(std::string filePath, std::string m_orientation = "RAS");
    Image(vtkImageData* normalized, std::string name, std::string age,
          std::string sourceLabel, std::string orientation);
    ~Image();

    bool loadFile();

    void createActors(vtkSmartPointer<vtkLookupTable> lut2d, 
                      vtkSmartPointer<vtkColorTransferFunction> ctf3d, 
                      vtkSmartPointer<vtkPiecewiseFunction> pwf3d);
    
    std::bitset<3> adjustActors(const double current_center[3]);

    vtkSmartPointer<vtkImageData> getImageData() const { return m_imageData; }
    std::vector<vtkSmartPointer<vtkProp>> getActors() const { return m_actors; }
    bool hasActor(int view, const vtkProp* prop) const {
        return view >= 0 && static_cast<size_t>(view) < m_actors.size() &&
               m_actors[view].GetPointer() == prop;
    }
    
    std::string getName() const { return m_patientName; }
    std::string getOrientation() const { return m_orientation; }
    std::string getAge() const { return m_patientAge; }
    std::string getPath() const { return m_path; }
    const std::string& getLoadError() const { return m_loadError; }
    const int* getResolution() const { return m_dimensions; }
    const double* getSpacing() const { return m_spacing; }
    
private:
    std::string m_path;
    std::string m_loadError;
    std::string m_orientation;
    std::string m_patientName = "unknown";
    std::string m_patientAge = "unknown";
    
    double m_spacing[3];
    int m_dimensions[3];
    double m_origin[3];

    vtkSmartPointer<vtkImageData> m_imageData;
    std::vector<vtkSmartPointer<vtkProp>> m_actors; 
    std::vector<vtkSmartPointer<vtkImageReslice>> m_reslices;
public:
    const std::vector<vtkSmartPointer<vtkImageReslice>>& getReslices() const { return m_reslices; }
    const std::vector<vtkSmartPointer<vtkImageMapToColors>>& getColormaps() const { return m_colormaps; }
private:
    std::vector<vtkSmartPointer<vtkImageMapToColors>> m_colormaps;
    vtkSmartPointer<vtkVolumeProperty> m_volumeProperty;

    void getOrthogonalMatrix(int direction, vtkMatrix4x4* matrix);
};

#endif
