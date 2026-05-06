import Foundation
import CoreBluetooth
import Combine

// MARK: - Constants
enum ToothbrushBLE {
    static let serviceUUID = CBUUID(string: "A6C5E9F2-7D4B-4A89-BA37-1C5F2AE31100")
    static let stateUUID = CBUUID(string: "A6C5E9F2-7D4B-4A89-BA37-1C5F2AE31101")
    static let durationUUID = CBUUID(string: "A6C5E9F2-7D4B-4A89-BA37-1C5F2AE31103")
}

enum BrushingMode: UInt8 {
    case off = 0
    case clean = 1
    case white = 2
    case gumCare = 3
    case done = 4
}

struct ToothbrushState {
    var mode: BrushingMode = .off
    var quadrant: UInt8 = 1
    var elapsedSeconds: UInt16 = 0
}

class ToothbrushManager: NSObject, ObservableObject {
    @Published var isConnected = false
    @Published var state = ToothbrushState()
    @Published var configuredDuration: UInt16 = 120
    
    private var centralManager: CBCentralManager!
    private var peripheral: CBPeripheral?
    private var durationCharacteristic: CBCharacteristic?
    
    override init() {
        super.init()
        centralManager = CBCentralManager(delegate: self, queue: nil)
    }
    
    /// Write a new session duration (in seconds) to the toothbrush.
    /// The toothbrush will clamp this to 30..600 on its end.
    func setDuration(_ seconds: UInt16) {
        guard let peripheral = peripheral,
              let characteristic = durationCharacteristic,
              isConnected else { return }
        
        var value = seconds.littleEndian
        let data = Data(bytes: &value, count: MemoryLayout<UInt16>.size)
        // Write WITH response, as per GATT contract
        peripheral.writeValue(data, for: characteristic, type: .withResponse)
    }
    
    private func parseState(from data: Data) {
        guard data.count >= 4 else { return }
        
        let modeByte = data[0]
        let quadByte = data[1]
        let elapsed = data.withUnsafeBytes { $0.load(fromByteOffset: 2, as: UInt16.self) }
        
        DispatchQueue.main.async {
            self.state.mode = BrushingMode(rawValue: modeByte) ?? .off
            self.state.quadrant = quadByte
            self.state.elapsedSeconds = UInt16(littleEndian: elapsed)
        }
    }
    
    private func parseDuration(from data: Data) {
        guard data.count >= 2 else { return }
        let duration = data.withUnsafeBytes { $0.load(as: UInt16.self) }
        DispatchQueue.main.async {
            self.configuredDuration = UInt16(littleEndian: duration)
        }
    }
}

// MARK: - CBCentralManagerDelegate
extension ToothbrushManager: CBCentralManagerDelegate {
    func centralManagerDidUpdateState(_ central: CBCentralManager) {
        if central.state == .poweredOn {
            // Start scanning for our specific service
            centralManager.scanForPeripherals(
                withServices: [ToothbrushBLE.serviceUUID],
                options: [CBCentralManagerScanOptionAllowDuplicatesKey: false]
            )
        } else {
            DispatchQueue.main.async {
                self.isConnected = false
            }
        }
    }
    
    func centralManager(_ central: CBCentralManager, didDiscover peripheral: CBPeripheral, advertisementData: [String : Any], rssi RSSI: NSNumber) {
        // Found our toothbrush! Stop scanning and connect
        self.peripheral = peripheral
        self.peripheral?.delegate = self
        centralManager.stopScan()
        centralManager.connect(peripheral, options: nil)
    }
    
    func centralManager(_ central: CBCentralManager, didConnect peripheral: CBPeripheral) {
        DispatchQueue.main.async {
            self.isConnected = true
        }
        peripheral.discoverServices([ToothbrushBLE.serviceUUID])
    }
    
    func centralManager(_ central: CBCentralManager, didDisconnectPeripheral peripheral: CBPeripheral, error: Error?) {
        DispatchQueue.main.async {
            self.isConnected = false
            self.state = ToothbrushState() // Reset state on disconnect
        }
        self.peripheral = nil
        self.durationCharacteristic = nil
        
        // Auto-reconnect if it drops
        if centralManager.state == .poweredOn {
            centralManager.scanForPeripherals(withServices: [ToothbrushBLE.serviceUUID], options: nil)
        }
    }
}

// MARK: - CBPeripheralDelegate
extension ToothbrushManager: CBPeripheralDelegate {
    func peripheral(_ peripheral: CBPeripheral, didDiscoverServices error: Error?) {
        guard let services = peripheral.services else { return }
        for service in services where service.uuid == ToothbrushBLE.serviceUUID {
            peripheral.discoverCharacteristics([ToothbrushBLE.stateUUID, ToothbrushBLE.durationUUID], for: service)
        }
    }
    
    func peripheral(_ peripheral: CBPeripheral, didDiscoverCharacteristicsFor service: CBService, error: Error?) {
        guard let characteristics = service.characteristics else { return }
        
        for characteristic in characteristics {
            switch characteristic.uuid {
            case ToothbrushBLE.stateUUID:
                peripheral.setNotifyValue(true, for: characteristic)
                // Read initial state just in case
                peripheral.readValue(for: characteristic)
                
            case ToothbrushBLE.durationUUID:
                self.durationCharacteristic = characteristic
                // Read the currently configured duration from the brush
                peripheral.readValue(for: characteristic)
                
            default:
                break
            }
        }
    }
    
    func peripheral(_ peripheral: CBPeripheral, didUpdateValueFor characteristic: CBCharacteristic, error: Error?) {
        guard let data = characteristic.value else { return }
        
        switch characteristic.uuid {
        case ToothbrushBLE.stateUUID:
            parseState(from: data)
        case ToothbrushBLE.durationUUID:
            parseDuration(from: data)
        default:
            break
        }
    }
    
    /// Called after every write-with-response. Re-read the duration so the UI
    /// reflects the canonical value the firmware actually stored (it may have
    /// clamped the request into the 30..600 range).
    func peripheral(_ peripheral: CBPeripheral, didWriteValueFor characteristic: CBCharacteristic, error: Error?) {
        if let error = error {
            print("Write failed for \(characteristic.uuid): \(error)")
            return
        }
        if characteristic.uuid == ToothbrushBLE.durationUUID {
            peripheral.readValue(for: characteristic)
        }
    }
}
