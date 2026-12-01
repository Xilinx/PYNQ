from google.protobuf.internal import enum_type_wrapper as _enum_type_wrapper
from google.protobuf import descriptor as _descriptor
from google.protobuf import message as _message
from typing import ClassVar as _ClassVar, Optional as _Optional, Union as _Union

DESCRIPTOR: _descriptor.FileDescriptor

class OpenRequest(_message.Message):
    __slots__ = ("owner", "base_address", "length", "boot_id", "overlay_marker")
    OWNER_FIELD_NUMBER: _ClassVar[int]
    BASE_ADDRESS_FIELD_NUMBER: _ClassVar[int]
    LENGTH_FIELD_NUMBER: _ClassVar[int]
    BOOT_ID_FIELD_NUMBER: _ClassVar[int]
    OVERLAY_MARKER_FIELD_NUMBER: _ClassVar[int]
    owner: str
    base_address: int
    length: int
    boot_id: str
    overlay_marker: str
    def __init__(self, owner: _Optional[str] = ..., base_address: _Optional[int] = ..., length: _Optional[int] = ..., boot_id: _Optional[str] = ..., overlay_marker: _Optional[str] = ...) -> None: ...

class OpenResponse(_message.Message):
    __slots__ = ()
    def __init__(self) -> None: ...

class TransferRequest(_message.Message):
    __slots__ = ("owner", "operation", "address", "data", "length", "repeated_start")
    class Operation(int, metaclass=_enum_type_wrapper.EnumTypeWrapper):
        __slots__ = ()
        SEND: _ClassVar[TransferRequest.Operation]
        RECEIVE: _ClassVar[TransferRequest.Operation]
        WAIT: _ClassVar[TransferRequest.Operation]
    SEND: TransferRequest.Operation
    RECEIVE: TransferRequest.Operation
    WAIT: TransferRequest.Operation
    OWNER_FIELD_NUMBER: _ClassVar[int]
    OPERATION_FIELD_NUMBER: _ClassVar[int]
    ADDRESS_FIELD_NUMBER: _ClassVar[int]
    DATA_FIELD_NUMBER: _ClassVar[int]
    LENGTH_FIELD_NUMBER: _ClassVar[int]
    REPEATED_START_FIELD_NUMBER: _ClassVar[int]
    owner: str
    operation: TransferRequest.Operation
    address: int
    data: bytes
    length: int
    repeated_start: bool
    def __init__(self, owner: _Optional[str] = ..., operation: _Optional[_Union[TransferRequest.Operation, str]] = ..., address: _Optional[int] = ..., data: _Optional[bytes] = ..., length: _Optional[int] = ..., repeated_start: bool = ...) -> None: ...

class TransferResponse(_message.Message):
    __slots__ = ("transferred", "data")
    TRANSFERRED_FIELD_NUMBER: _ClassVar[int]
    DATA_FIELD_NUMBER: _ClassVar[int]
    transferred: int
    data: bytes
    def __init__(self, transferred: _Optional[int] = ..., data: _Optional[bytes] = ...) -> None: ...
